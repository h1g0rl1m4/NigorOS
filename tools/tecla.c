/* tecla COMBINAÇÃO... — carrega teclas no DISPLAY atual (ex.: tecla ctrl+c a b Return).
 * Só para os ensaios no Xephyr. cc tecla.c -lX11 -lXtst */
#include <X11/Xlib.h>
#include <X11/extensions/XTest.h>
#include <string.h>
#include <unistd.h>

static void press(Display* d, const char* name, int down) {
    const char* real = !strcmp(name, "ctrl") ? "Control_L" : !strcmp(name, "shift") ? "Shift_L"
                     : !strcmp(name, "super") ? "Super_L" : !strcmp(name, "alt") ? "Alt_L" : name;
    KeyCode k = XKeysymToKeycode(d, XStringToKeysym(real));
    if (k) XTestFakeKeyEvent(d, k, down, 0);
}

int main(int argc, char** argv) {
    Display* d = XOpenDisplay(0);
    if (!d) return 1;
    for (int i = 1; i < argc; ++i) {
        char buf[128], *parts[8];
        int n = 0;
        strncpy(buf, argv[i], sizeof buf - 1);
        buf[sizeof buf - 1] = 0;
        for (char* p = strtok(buf, "+"); p && n < 8; p = strtok(0, "+")) parts[n++] = p;
        for (int j = 0; j < n; ++j) press(d, parts[j], True);
        for (int j = n - 1; j >= 0; --j) press(d, parts[j], False);
        XFlush(d);
        usleep(80000);
    }
    XCloseDisplay(d);
    return 0;
}

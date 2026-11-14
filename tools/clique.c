/* clique X Y [BOTAO] — carrega num botão (1 por omissão; 4/5 = roda) em (X,Y) do ecrã do DISPLAY atual.
 * Só para os ensaios no Xephyr (tools/ensaio.sh). cc clique.c -lX11 -lXtst */
#include <X11/Xlib.h>
#include <X11/extensions/XTest.h>
#include <stdlib.h>
int main(int argc, char** argv) {
    Display* d = XOpenDisplay(0);
    if (!d || argc < 3) return 1;
    XTestFakeMotionEvent(d, 0, atoi(argv[1]), atoi(argv[2]), 0);
    int b = argc > 3 ? atoi(argv[3]) : 1;
    XTestFakeButtonEvent(d, b, True, 0);
    XTestFakeButtonEvent(d, b, False, 0);
    XFlush(d);
    XCloseDisplay(d);
    return 0;
}

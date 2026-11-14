/* tray-cliente [COR] — ícone de ensaio para a bandeja: um quadrado de cor que se
 * acopla por XEmbed a _NET_SYSTEM_TRAY_S0. Só para os ensaios no Xephyr.
 * cc tray-cliente.c -lX11 */
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <stdio.h>
#include <unistd.h>

int main(int argc, char** argv) {
    Display* d = XOpenDisplay(0);
    if (!d) return 1;
    XColor c, exact;
    XAllocNamedColor(d, DefaultColormap(d, 0), argc > 1 ? argv[1] : "orange", &c, &exact);
    Window w = XCreateSimpleWindow(d, DefaultRootWindow(d), 0, 0, 24, 24, 0, 0, c.pixel);
    unsigned long info[2] = {0, 1};   /* versão 0, XEMBED_MAPPED */
    XChangeProperty(d, w, XInternAtom(d, "_XEMBED_INFO", False), XInternAtom(d, "_XEMBED_INFO", False),
                    32, PropModeReplace, (unsigned char*)info, 2);
    Window tray = XGetSelectionOwner(d, XInternAtom(d, "_NET_SYSTEM_TRAY_S0", False));
    if (tray == None) { fprintf(stderr, "sem bandeja\n"); return 1; }
    XEvent e = {0};
    e.xclient.type = ClientMessage;
    e.xclient.window = tray;
    e.xclient.message_type = XInternAtom(d, "_NET_SYSTEM_TRAY_OPCODE", False);
    e.xclient.format = 32;
    e.xclient.data.l[0] = CurrentTime;
    e.xclient.data.l[1] = 0; /* SYSTEM_TRAY_REQUEST_DOCK */
    e.xclient.data.l[2] = w;
    XSendEvent(d, tray, False, NoEventMask, &e);
    XFlush(d);
    for (;;) { XEvent ev; XNextEvent(d, &ev); }
}

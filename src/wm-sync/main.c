/* nigor-wm-sync — duas funções:
 * 1) ao mudar o ecrã, readapta janelas que o preenchiam (resize direto +
 *    ConfigureNotify sintético; apps Electron/Chromium aplicam o frame);
 * 2) maximização: o nigor-wm não implementa _NET_WM_STATE, por isso este
 *    daemon atende esses pedidos dos apps e o atalho _NIGOR_WM_TOGGLE,
 *    maximizando/restaurando na área de trabalho (root menos a barra de 22px).
 * Uso CLI: nigor-wm-sync            → daemon (arrancado pelo session-start)
 *           nigor-wm-sync toggle [0xHEX] → alternar maximização da janela
 *                                           ativa (ou da indicada). */
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/extensions/Xrandr.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define BAR_H 22
#define MAXE 64

typedef struct {
    Window w;
    int x, y, wd, ht;   /* geometria pré-maximização */
    int maximized;
} Entry;

static Entry ents[MAXE];
static Window rootwin;
static int rootW, rootH;

static int ign_err(Display *d, XErrorEvent *e) { (void)d; (void)e; return 0; }

static Entry *ent(Window w, int create)
{
    for (int i = 0; i < MAXE; i++)
        if (ents[i].w == w)
            return &ents[i];
    if (create)
        for (int i = 0; i < MAXE; i++)
            if (!ents[i].w) { ents[i].w = w; return &ents[i]; }
    return NULL;
}

static void send_cn(Display *d, Window w, int x, int y, int W, int H)
{
    XEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.xconfigure.type = ConfigureNotify;
    ev.xconfigure.send_event = True;
    ev.xconfigure.display = d;
    ev.xconfigure.event = w;
    ev.xconfigure.window = w;
    ev.xconfigure.x = x; ev.xconfigure.y = y;
    ev.xconfigure.width = W; ev.xconfigure.height = H;
    XSendEvent(d, w, False, StructureNotifyMask, &ev);
}

static void nudge(Display *d, Window w, int x, int y, int W, int H)
{
    XMoveResizeWindow(d, w, x, y, W, H);
    XSync(d, False);
    send_cn(d, w, x, y, W, H);
    XSync(d, False);
}

static void toggle_win(Display *d, Window w, const char *why)
{
    unsigned bw;
    Window r, child;
    int x, y;
    unsigned wd, ht;
    if (!XGetGeometry(d, w, &r, &x, &y, &wd, &ht, &bw, &bw))
        return;
    XTranslateCoordinates(d, w, rootwin, 0, 0, &x, &y, &child);
    Entry *e = ent(w, 1);
    if (!e)
        return;
    /* apps Electron/Chromium re-configuram-se e o layout do WM empurra-os
     * mais BAR_H px para baixo: compensamos pedindo y-BAR_H. */
    if (e->maximized) {
        int ry = e->y - BAR_H;
        if (ry < 0)
            ry = e->y;
        printf("wm-sync: %s: 0x%lx restaurar %dx%d+%d+%d\n",
               why, w, e->wd, e->ht, e->x, e->y);
        nudge(d, w, e->x, ry, e->wd, e->ht);
        e->maximized = 0;
    } else {
        e->x = x; e->y = y; e->wd = wd; e->ht = ht;
        printf("wm-sync: %s: 0x%lx maximizar (era %dx%d+%d+%d)\n",
               why, w, wd, ht, x, y);
        nudge(d, w, 0, 0, rootW, rootH - BAR_H);
        e->maximized = 1;
    }
    fflush(stdout);
}

static Window active_win(Display *d)
{
    Atom a = XInternAtom(d, "_NET_ACTIVE_WINDOW", False), act;
    int fmt;
    unsigned long n, aa;
    unsigned char *p = NULL;
    Window w = None;
    if (XGetWindowProperty(d, rootwin, a, 0, 1, False, XA_WINDOW,
                           &act, &fmt, &n, &aa, &p) == Success && p && n > 0) {
        w = *(Window *)p;
        XFree(p);
    }
    return w;
}

static void resync(Display *d, int oldW, int oldH, int newW, int newH)
{
    rootW = newW;
    rootH = newH;
    Atom cla = XInternAtom(d, "_NET_CLIENT_LIST", False);
    Atom act;
    int fmt;
    unsigned long n, aa;
    unsigned char *prop = NULL;
    if (XGetWindowProperty(d, rootwin, cla, 0, 4096, False, XA_WINDOW,
                           &act, &fmt, &n, &aa, &prop) != Success || !prop)
        return;
    Window *ws = (Window *)prop;
    for (unsigned long i = 0; i < n; i++) {
        XWindowAttributes wa;
        if (!XGetWindowAttributes(d, ws[i], &wa))
            continue;
        int gx, gy;
        Window ch;
        if (!XTranslateCoordinates(d, ws[i], rootwin, 0, 0, &gx, &gy, &ch))
            continue;
        int fitW = wa.width * 4 >= oldW * 3 && gx <= 2;
        int margin = oldH - (gy + wa.height);
        int fitH = wa.height * 4 >= oldH * 3 && gy >= 0 &&
                   margin >= 0 && margin * 4 < oldH;
        int nw = wa.width, nh = wa.height;
        if (fitW)
            nw = newW;
        if (fitH) {
            nh = newH - gy - margin;
            if (nh < 200)
                nh = newH - gy;
        }
        if (fitW || fitH) {
            Entry *e = ent(ws[i], 0);
            if (e && e->maximized) {
                e->wd = nw; e->ht = nh; e->x = gx; e->y = gy;
            }
            printf("wm-sync: ecrã: 0x%lx %dx%d -> %dx%d (+%d+%d) [resize+CN]\n",
                   ws[i], wa.width, wa.height, nw, nh, gx, gy);
            nudge(d, ws[i], gx, gy, nw, nh);
        }
    }
    XFree(prop);
    fflush(stdout);
}

static int run_daemon(void)
{
    Display *d = XOpenDisplay(NULL);
    if (!d) { fprintf(stderr, "nigor-wm-sync: sem ligação ao X\n"); return 1; }
    XSetErrorHandler(ign_err);
    int eb, rb;
    if (!XRRQueryExtension(d, &eb, &rb)) {
        fprintf(stderr, "nigor-wm-sync: Xrandr indisponível\n");
        return 1;
    }
    rootwin = DefaultRootWindow(d);
    XWindowAttributes ra;
    XGetWindowAttributes(d, rootwin, &ra);
    rootW = ra.width; rootH = ra.height;
    XSelectInput(d, rootwin, StructureNotifyMask | SubstructureNotifyMask);
    XRRSelectInput(d, rootwin, RRScreenChangeNotifyMask);
    Atom toggle_a = XInternAtom(d, "_NIGOR_WM_TOGGLE", False);
    Atom state_a  = XInternAtom(d, "_NET_WM_STATE", False);
    Atom mv_a     = XInternAtom(d, "_NET_WM_STATE_MAXIMIZED_VERT", False);
    Atom mh_a     = XInternAtom(d, "_NET_WM_STATE_MAXIMIZED_HORZ", False);
    printf("nigor-wm-sync: root %dx%d, daemon pronto\n", rootW, rootH);
    fflush(stdout);
    XEvent ev;
    for (;;) {
        XNextEvent(d, &ev);
        if (ev.type == ClientMessage) {
            if (ev.xclient.message_type == toggle_a) {
                Window w = ev.xclient.window;
                if (w == None || w == rootwin)
                    w = active_win(d);
                if (w)
                    toggle_win(d, w, "toggle");
                continue;
            }
            if (ev.xclient.message_type == state_a) {
                long act0 = ev.xclient.data.l[0];
                Atom s1 = (Atom)ev.xclient.data.l[1];
                Atom s2 = (Atom)ev.xclient.data.l[2];
                if (s1 != mv_a && s1 != mh_a && s2 != mv_a && s2 != mh_a)
                    continue;
                Window w = ev.xclient.window;
                Entry *e = ent(w, 1);
                int ismax = e && e->maximized;
                if (act0 == 1 && !ismax)
                    toggle_win(d, w, "_NET_WM_STATE add");
                else if (act0 == 0 && ismax)
                    toggle_win(d, w, "_NET_WM_STATE remove");
                else if (act0 == 2)
                    toggle_win(d, w, "_NET_WM_STATE toggle");
            }
            continue;
        }
        if (ev.type == eb + RRScreenChangeNotify)
            XRRUpdateConfiguration(&ev);
        XGetWindowAttributes(d, rootwin, &ra);
        if (ra.width != rootW || ra.height != rootH) {
            printf("wm-sync: ecrã %dx%d -> %dx%d\n", rootW, rootH, ra.width, ra.height);
            resync(d, rootW, rootH, ra.width, ra.height);
        }
    }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc > 1 && strcmp(argv[1], "toggle") == 0) {
        Display *d = XOpenDisplay(NULL);
        if (!d) { fprintf(stderr, "nigor-wm-sync: sem X\n"); return 1; }
        XSetErrorHandler(ign_err);
        rootwin = DefaultRootWindow(d);
        Window w = None;
        if (argc > 2)
            w = strtoul(argv[2], NULL, 16);
        else
            w = active_win(d);
        if (w == None) { puts("nigor-wm-sync: sem janela ativa"); return 1; }
        Atom t = XInternAtom(d, "_NIGOR_WM_TOGGLE", False);
        XEvent ev;
        memset(&ev, 0, sizeof ev);
        ev.xclient.type = ClientMessage;
        ev.xclient.send_event = True;
        ev.xclient.display = d;
        ev.xclient.window = w;
        ev.xclient.message_type = t;
        ev.xclient.format = 32;
        XSendEvent(d, rootwin, False, SubstructureNotifyMask, &ev);
        XSync(d, False);
        XCloseDisplay(d);
        return 0;
    }
    return run_daemon();
}

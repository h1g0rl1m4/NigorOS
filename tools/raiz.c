/* raiz FICHEIRO.ppm — põe um PPM (P6) como fundo do root e publica _XROOTPMAP_ID, como o feh.
 * Só para os ensaios no Xephyr (o feh não publica a propriedade no Xephyr). cc raiz.c -lX11 */
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <stdio.h>
#include <stdlib.h>
int main(int c, char** v) {
    FILE* f = c > 1 ? fopen(v[1], "rb") : NULL; int w, h, m;
    if (!f || fscanf(f, "P6 %d %d %d", &w, &h, &m) != 3) return 1;
    fgetc(f);
    unsigned char* rgb = malloc((size_t)w * h * 3);
    if (fread(rgb, 3, (size_t)w * h, f) != (size_t)w * h) return 1;
    Display* d = XOpenDisplay(0); if (!d) return 1;
    int s = DefaultScreen(d); Window r = RootWindow(d, s);
    XSetCloseDownMode(d, RetainPermanent);
    Pixmap p = XCreatePixmap(d, r, w, h, DefaultDepth(d, s));
    unsigned* px = malloc((size_t)w * h * 4);
    for (int i = 0; i < w * h; ++i) px[i] = rgb[3*i] << 16 | rgb[3*i+1] << 8 | rgb[3*i+2];
    XImage* im = XCreateImage(d, DefaultVisual(d, s), DefaultDepth(d, s), ZPixmap, 0, (char*)px, w, h, 32, 0);
    XPutImage(d, p, DefaultGC(d, s), im, 0, 0, 0, 0, w, h);
    Atom a = XInternAtom(d, "_XROOTPMAP_ID", False), e = XInternAtom(d, "ESETROOT_PMAP_ID", False);
    XChangeProperty(d, r, a, XA_PIXMAP, 32, PropModeReplace, (unsigned char*)&p, 1);
    XChangeProperty(d, r, e, XA_PIXMAP, 32, PropModeReplace, (unsigned char*)&p, 1);
    XSetWindowBackgroundPixmap(d, r, p); XClearWindow(d, r); XCloseDisplay(d); return 0;
}

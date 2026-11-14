#pragma once
#include <X11/Xlib.h>
#include <X11/extensions/Xrandr.h>
#include <algorithm>
#include <vector>
#include <limits>
#include <string>

namespace nigor_display {
struct Rect { int x=0, y=0, w=1, h=1; };
inline bool same(Rect a, Rect b) { return a.x==b.x && a.y==b.y && a.w==b.w && a.h==b.h; }
inline Rect rootRect(Display* d) {
    XWindowAttributes a{};
    XGetWindowAttributes(d, DefaultRootWindow(d), &a);
    return {0, 0, std::max(1,a.width), std::max(1,a.height)};
}
inline std::vector<Rect> monitors(Display* d) {
    std::vector<Rect> result;
    int major=1, minor=5, count=0;
    if (XRRQueryVersion(d,&major,&minor) && (major>1 || (major==1 && minor>=5))) {
        auto* list=XRRGetMonitors(d,DefaultRootWindow(d),True,&count);
        for(int i=0;list && i<count;++i) {
            if(list[i].width<=0 || list[i].height<=0) continue;
            Rect r{list[i].x,list[i].y,list[i].width,list[i].height};
            if(list[i].primary) result.insert(result.begin(),r); else result.push_back(r);
        }
        if(list) XRRFreeMonitors(list);
    }
    if(result.empty()) result.push_back(rootRect(d));
    return result;
}
inline Rect primary(Display* d) { return monitors(d).front(); }
// Barras dos ecrãs secundários: cada uma publica o seu estado oculto (0 = visível)
// em _NIGOR_BAR_HIDDEN_<x>_<y> e é dona da seleção _NIGOR_BAR_AT_<x>_<y>. A barra do
// ecrã principal mantém o nome antigo _NIGOR_BAR_HIDDEN.
inline std::string barAtom(const char* prefix, Rect m) {
    return std::string(prefix) + std::to_string(m.x) + "_" + std::to_string(m.y);
}
inline std::string barHiddenName(Rect m) { return barAtom("_NIGOR_BAR_HIDDEN_", m); }
inline std::string barOwnerName(Rect m) { return barAtom("_NIGOR_BAR_AT_", m); }
inline Rect containing(Display* d, Rect window) {
    auto list=monitors(d);
    Rect best=list.front(); long long bestArea=-1, bestDistance=std::numeric_limits<long long>::max();
    for(auto r:list) {
        const long long area=1LL*std::max(0,std::min(r.x+r.w,window.x+window.w)-std::max(r.x,window.x)) *
            std::max(0,std::min(r.y+r.h,window.y+window.h)-std::max(r.y,window.y));
        const long long dx=(2LL*window.x+window.w)-(2LL*r.x+r.w), dy=(2LL*window.y+window.h)-(2LL*r.y+r.h);
        const long long distance=dx*dx+dy*dy;
        if(area>bestArea || (area==bestArea && distance<bestDistance)) { best=r;bestArea=area;bestDistance=distance; }
    }
    return best;
}
inline Rect fit(Rect window,Rect area) {
    window.w=std::clamp(window.w,1,area.w);window.h=std::clamp(window.h,1,area.h);
    window.x=std::clamp(window.x,area.x,area.x+area.w-window.w);
    window.y=std::clamp(window.y,area.y,area.y+area.h-window.h);
    return window;
}
inline int subscribe(Display* d) {
    int base=0,error=0;
    if(!XRRQueryExtension(d,&base,&error)) return -1;
    int major=1,minor=2; XRRQueryVersion(d,&major,&minor);
    long mask=RRScreenChangeNotifyMask|RRCrtcChangeNotifyMask|RROutputChangeNotifyMask|RROutputPropertyNotifyMask;
    if(major>1 || (major==1 && minor>=4)) mask|=RRResourceChangeNotifyMask;
    XRRSelectInput(d,DefaultRootWindow(d),mask);
    return base;
}
inline bool changed(Display* d,XEvent& e,int base) {
    if(base>=0 && e.type==base+RRScreenChangeNotify) { XRRUpdateConfiguration(&e);return true; }
    return (base>=0 && e.type==base+RRNotify) || (e.type==ConfigureNotify && e.xconfigure.window==DefaultRootWindow(d));
}
}

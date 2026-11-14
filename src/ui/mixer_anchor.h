#pragma once
// MIXER-FLOW-007: data-only anchor; shared by the launcher and the existing
// per-X-session mailbox. Coordinates are root coordinates, never shell text.
#include <X11/Xlib.h>
#include <X11/extensions/Xrandr.h>
#include <X11/Xatom.h>
#include <algorithm>
#include <charconv>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace mixer_anchor {
enum class Edge : int { Bottom=1, Top=2, Left=3, Right=4 };
struct Rect { int x=0,y=0,w=0,h=0; };
struct Anchor : Rect {
    Edge edge=Edge::Bottom;
    bool valid() const {
        return x>=-32768 && y>=-32768 && w>0 && h>0 && w<=32767 && h<=32767 &&
            static_cast<int64_t>(x)+w<=32767 && static_cast<int64_t>(y)+h<=32767 &&
            static_cast<int>(edge)>=1 && static_cast<int>(edge)<=4;
    }
};
inline bool integer(std::string_view text,int& value) {
    const auto result=std::from_chars(text.data(),text.data()+text.size(),value);
    return !text.empty() && result.ec==std::errc{} && result.ptr==text.data()+text.size();
}
inline std::optional<Anchor> parse(const char* x,const char* y,const char* w,const char* h,const char* edge) {
    Anchor a;
    if(!integer(x,a.x)||!integer(y,a.y)||!integer(w,a.w)||!integer(h,a.h))return {};
    const std::string_view e(edge);
    if(e=="bottom")a.edge=Edge::Bottom;
    else if(e=="top")a.edge=Edge::Top;
    else if(e=="left")a.edge=Edge::Left;
    else if(e=="right")a.edge=Edge::Right;
    else return {};
    return a.valid()?std::optional<Anchor>(a):std::nullopt;
}
inline Anchor decode(const XClientMessageEvent& e) {
    Anchor a;
    a.x=static_cast<int32_t>(e.data.l[0]);a.y=static_cast<int32_t>(e.data.l[1]);
    a.w=static_cast<int32_t>(e.data.l[2]);a.h=static_cast<int32_t>(e.data.l[3]);
    a.edge=static_cast<Edge>(static_cast<int32_t>(e.data.l[4]));return a;
}
inline void encode(XClientMessageEvent& e,const Anchor& a) {
    e.data.l[0]=a.x;e.data.l[1]=a.y;e.data.l[2]=a.w;e.data.l[3]=a.h;e.data.l[4]=static_cast<int>(a.edge);
}
inline bool monitorValid(Rect m) {
    return m.w>0 && m.h>0 && m.w<=32767 && m.h<=32767 && m.x>=-32768 && m.y>=-32768 &&
        static_cast<int64_t>(m.x)+m.w<=32767 && static_cast<int64_t>(m.y)+m.h<=32767;
}
inline std::optional<Rect> place(const Anchor& a,const std::vector<Rect>& monitors,int preferredW=520,int preferredH=760,std::optional<Rect> workArea={}) {
    if(!a.valid()||preferredW<1||preferredH<1)return {};
    const int cx=a.x+a.w/2,cy=a.y+a.h/2;
    const Rect* monitor=nullptr;
    int64_t best=INT64_MAX,bestArea=INT64_MAX;
    for(const auto& m:monitors) {
        if(!monitorValid(m))continue;
        // Distance to the rectangle, not to its centre: handles unequal monitors.
        const int dx=cx-std::clamp(cx,m.x,m.x+m.w-1),dy=cy-std::clamp(cy,m.y,m.y+m.h-1);
        const int64_t distance=static_cast<int64_t>(dx)*dx+static_cast<int64_t>(dy)*dy;
        const int64_t area=static_cast<int64_t>(m.w)*m.h;
        // RandR can expose an aggregate monitor alongside explicit monitors.
        // Prefer the specific rectangle if both contain the anchor.
        if(distance<best||(distance==best&&area<bestArea)){best=distance;bestArea=area;monitor=&m;}
    }
    if(!monitor)return {};
    Rect m=*monitor;
    // EWMH workarea is the desktop's usable root rectangle after dock struts.
    // Intersect it with the monitor selected for the icon; if the WM does not
    // publish an overlapping workarea, preserve the established monitor bound.
    if (workArea && monitorValid(*workArea)) {
        const int64_t left=std::max<int64_t>(m.x,workArea->x);
        const int64_t top=std::max<int64_t>(m.y,workArea->y);
        const int64_t right=std::min<int64_t>(static_cast<int64_t>(m.x)+m.w,
                                             static_cast<int64_t>(workArea->x)+workArea->w);
        const int64_t bottom=std::min<int64_t>(static_cast<int64_t>(m.y)+m.h,
                                              static_cast<int64_t>(workArea->y)+workArea->h);
        if (right>left && bottom>top)
            m={static_cast<int>(left),static_cast<int>(top),static_cast<int>(right-left),static_cast<int>(bottom-top)};
    }
    constexpr int gap=8;
    const int above=std::clamp(a.y-gap,m.y,m.y+m.h);
    const int below=std::clamp(a.y+a.h+gap,m.y,m.y+m.h);
    const int left=std::clamp(a.x-gap,m.x,m.x+m.w);
    const int right=std::clamp(a.x+a.w+gap,m.x,m.x+m.w);
    Rect region;
    if(a.edge==Edge::Bottom||a.edge==Edge::Top) {
        Rect upper{m.x,m.y,m.w,above-m.y},lower{m.x,below,m.w,m.y+m.h-below};
        region=a.edge==Edge::Bottom?upper:lower;
        const Rect alternative=a.edge==Edge::Bottom?lower:upper;
        if(region.h<std::min(540,preferredH) && alternative.h>region.h)region=alternative;
    }else{
        Rect lhs{m.x,m.y,left-m.x,m.h},rhs{right,m.y,m.x+m.w-right,m.h};
        region=a.edge==Edge::Right?lhs:rhs;
        const Rect alternative=a.edge==Edge::Right?rhs:lhs;
        if(region.w<std::min(320,preferredW) && alternative.w>region.w)region=alternative;
    }
    if(region.w<1||region.h<1)return {};
    Rect panel{0,0,std::min(preferredW,region.w),std::min(preferredH,region.h)};
    panel.x=std::clamp(cx-panel.w/2,region.x,region.x+region.w-panel.w);
    panel.y=std::clamp(cy-panel.h/2,region.y,region.y+region.h-panel.h);
    // Attach to the near edge of the selected free region.
    if(a.edge==Edge::Bottom||a.edge==Edge::Top)
        panel.y=region.y==m.y?region.y+region.h-panel.h:region.y;
    else panel.x=region.x==m.x?region.x+region.w-panel.w:region.x;
    return panel;
}
inline std::optional<Rect> workArea(Display* d) {
    if (!d) return {};
    const Window root=DefaultRootWindow(d);
    const Atom cardinal=XInternAtom(d,"CARDINAL",False);
    const Atom currentAtom=XInternAtom(d,"_NET_CURRENT_DESKTOP",True);
    const Atom workAtom=XInternAtom(d,"_NET_WORKAREA",True);
    if (workAtom==None) return {};
    unsigned long desktop=0;
    if (currentAtom!=None) {
        Atom type=None;int format=0;unsigned long count=0,after=0;unsigned char* data=nullptr;
        if (XGetWindowProperty(d,root,currentAtom,0,1,False,cardinal,&type,&format,&count,&after,&data)==Success &&
            type==cardinal && format==32 && count>=1 && data)
            desktop=reinterpret_cast<unsigned long*>(data)[0];
        if (data) XFree(data);
    }
    if (desktop>1023) return {};
    Atom type=None;int format=0;unsigned long count=0,after=0;unsigned char* data=nullptr;
    const long words=static_cast<long>((desktop+1)*4);
    if (XGetWindowProperty(d,root,workAtom,0,words,False,cardinal,&type,&format,&count,&after,&data)!=Success ||
        type!=cardinal || format!=32 || count<(desktop+1)*4 || !data) {
        if (data) XFree(data);
        return {};
    }
    const auto* values=reinterpret_cast<unsigned long*>(data)+desktop*4;
    Rect area{static_cast<int32_t>(static_cast<uint32_t>(values[0])),
              static_cast<int32_t>(static_cast<uint32_t>(values[1])),
              static_cast<int32_t>(static_cast<uint32_t>(values[2])),
              static_cast<int32_t>(static_cast<uint32_t>(values[3]))};
    XFree(data);
    return monitorValid(area)?std::optional<Rect>(area):std::nullopt;
}
inline std::vector<Rect> monitors(Display* d) {
    std::vector<Rect> result;
    const Window root=DefaultRootWindow(d);
    int event=0,error=0,major=1,minor=5;
    if(XRRQueryExtension(d,&event,&error)&&XRRQueryVersion(d,&major,&minor)) {
        if(major>1||(major==1&&minor>=5)) {
            int count=0;XRRMonitorInfo* info=XRRGetMonitors(d,root,True,&count);
            if(info){for(int i=0;i<count;++i){Rect r{info[i].x,info[i].y,info[i].width,info[i].height};if(monitorValid(r))result.push_back(r);}XRRFreeMonitors(info);}
        }
        if(result.empty()&&(major>1||(major==1&&minor>=3))) {
            XRRScreenResources* resources=XRRGetScreenResourcesCurrent(d,root);
            if(resources){
                for(int i=0;i<resources->ncrtc;++i){
                    XRRCrtcInfo* info=XRRGetCrtcInfo(d,resources,resources->crtcs[i]);
                    if(info){Rect r{info->x,info->y,static_cast<int>(info->width),static_cast<int>(info->height)};if(monitorValid(r))result.push_back(r);XRRFreeCrtcInfo(info);}
                }
                XRRFreeScreenResources(resources);
            }
        }
    }
    if(result.empty())result.push_back({0,0,DisplayWidth(d,DefaultScreen(d)),DisplayHeight(d,DefaultScreen(d))});
    return result;
}
} // namespace mixer_anchor

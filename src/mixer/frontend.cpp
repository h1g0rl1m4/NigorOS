#include "../ui/appearance.h"
// NigorOS Flow mixer: AUDIO-006 presentation; --demo never opens audio.
#include "demo_data.h"
#include "audio_port.h"
#include "mixer_instance.h"
#include <memory>
#include <chrono>
#include "../ui/fluent.h"
#include "../ui/dynamic_glass.h"
#include <poll.h>
#include <X11/Xft/Xft.h>
#include <X11/Xatom.h>
#include <X11/keysym.h>
#include <X11/cursorfont.h>
#include <array>
#include <iostream>
#include <sstream>

namespace {
using namespace mixer_view;
struct Control { std::string key; Rect rect; bool enabled=true; };
class Frontend {
    Display* d=nullptr; Window w=0; GC gc=0; Pixmap pix=0;
    XftDraw* xd=nullptr; XftFont *normal=nullptr,*small=nullptr,*title=nullptr;
    std::array<XftColor,8> colors{};
    // Flow tokens: no shared theme files modified.
    bool paletteReady=false;
    bool applyTheme() {
        const int screen=DefaultScreen(d);
        const auto& hex=nigor_appearance::panel(nigor_appearance::light());
        std::array<XftColor,8> next{};
        for(std::size_t i=0;i<next.size();++i) {
            if(!XftColorAllocName(d,DefaultVisual(d,screen),DefaultColormap(d,screen),hex[i],&next[i])) {
                for(std::size_t j=0;j<i;++j)XftColorFree(d,DefaultVisual(d,screen),DefaultColormap(d,screen),&next[j]);
                return false;
            }
        }
        if(paletteReady)for(auto& col:colors)XftColorFree(d,DefaultVisual(d,screen),DefaultColormap(d,screen),&col);
        colors=next;paletteReady=true;dirty=true;
        return true;
    }
    ViewState state=mixer_demo::make(); SliderDrag drag;
    int width=520,height=760,offset=0,outputOffset=0,scenario=0,serial=0;
    // Preserve the existing 540px logical layout in a scrollable viewport on
    // short monitors. Only the viewport is resized; controls retain hit zones.
    int viewportHeight=760,viewportOffset=0;
    std::optional<mixer_anchor::Anchor> origin;
    bool demo=false;
    nigor_liquid::LiveWindowGlass glass{"mixer", true};
    std::unique_ptr<mixer_live::AudioPort> audioPort;
    std::unique_ptr<mixer_live::Presenter> presenter;
    static int64_t nowMs(){return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();}
    void pump(){
        presenter->tick(nowMs());
        if(presenter->takeCancel())cancel();
        if(presenter->takeChanged()){state=presenter->view();clampScroll();dirty=true;}
    }
    bool running=true,dirty=true,inspect=false,grabbed=false;
    std::string focus="vol:master",hover;
    std::vector<Control> controls;
    Atom wmDelete=0; Cursor hand=0,arrow=0;
    Layout layout() const { return {width,height}; }
    unsigned long c(int n) const { return colors[n].pixel; }
    bool glassOn() const {return glass.panel.on&&glass.panel.g.w==width&&glass.panel.g.h==viewportHeight;}
    void rounded(Rect r,int radius,int fill) {
        // Com vidro, cartões, cursor e sombras são vidro tingido (translúcido); o resto é sólido.
        if(glassOn()&&nigor_liquid::cardAlpha(fill)>0){
            nigor_liquid::card(d,pix,gc,glass.panel.g,r.x,r.y,r.w,r.h,radius,
                               nigor_glass::rgb(nigor_appearance::panel(nigor_appearance::light())[static_cast<size_t>(fill)]),
                               nigor_liquid::cardAlpha(fill),viewportOffset);
            return;
        }
        ember::rounded(d,pix,gc,r.x,r.y,r.w,r.h,radius,c(fill));
    }
    int textWidth(const std::string& s,XftFont* f) const {
        XGlyphInfo ext{}; XftTextExtentsUtf8(d,f,reinterpret_cast<const FcChar8*>(s.data()),static_cast<int>(s.size()),&ext);return ext.xOff;
    }
    std::string elide(std::string s,int max,XftFont* f) const {
        if(textWidth(s,f)<=max) return s;
        while(!s.empty() && textWidth(s+"…",f)>max) {
            do { s.pop_back(); } while(!s.empty() && (static_cast<unsigned char>(s.back())&0xc0)==0x80);
            // Strip a remaining UTF-8 lead byte when removing its continuation.
            if(!s.empty() && static_cast<unsigned char>(s.back())>=0xc0) s.pop_back();
        }
        return s+"…";
    }
    void text(int x,int y,const std::string& s,int color=4,XftFont* f=nullptr,int max=10000) {
        f=f?f:normal; auto str=elide(s,max,f);
        XftDrawStringUtf8(xd,&colors[color],f,x,y,reinterpret_cast<const FcChar8*>(str.data()),static_cast<int>(str.size()));
    }
    void ring(Rect r) {
        fluent::roundedStroke(d,pix,gc,r.x-2,r.y-2,r.w+4,r.h+4,9,c(3));
    }
    void add(std::string key,Rect r,bool enabled=true) { controls.push_back({std::move(key),r,enabled}); }
    void button(const std::string& key,Rect r,const std::string& label,bool active=false,bool enabled=true) {
        rounded(r,9,active?2:(hover==key?6:1));
        if(focus==key && enabled) ring(r);
        text(r.x+(r.w-textWidth(label,small))/2,r.y+(r.h+small->ascent-small->descent)/2,label,enabled?4:5,small,r.w-8);
        add(key,r,enabled);
    }
    void speaker(int x,int y,bool muted,int color=4) {
        XSetForeground(d,gc,c(color)); XSetLineAttributes(d,gc,2,LineSolid,CapRound,JoinRound);
        XPoint points[]={{static_cast<short>(x),static_cast<short>(y+6)},{static_cast<short>(x+5),static_cast<short>(y+6)},
            {static_cast<short>(x+11),static_cast<short>(y+1)},{static_cast<short>(x+11),static_cast<short>(y+19)},
            {static_cast<short>(x+5),static_cast<short>(y+14)},{static_cast<short>(x),static_cast<short>(y+14)}};
        XFillPolygon(d,pix,gc,points,6,Nonconvex,CoordModeOrigin);
        if(muted) { XDrawLine(d,pix,gc,x+16,y+6,x+23,y+14);XDrawLine(d,pix,gc,x+23,y+6,x+16,y+14); }
        else { XDrawArc(d,pix,gc,x+10,y+2,12,16,-65*64,130*64); }
        XSetLineAttributes(d,gc,0,LineSolid,CapButt,JoinMiter);
    }
    void slider(const AudioSessionView& s,Rect r) {
        const auto key="vol:"+s.id; const bool enabled=state.enabled(s.id);
        const int y=r.y+r.h/2, thumb=r.x+static_cast<int>(std::lround((r.w-1)*s.volume/100.0));
        rounded({r.x,y-3,r.w,6},3,6);
        if(s.volume) rounded({r.x,y-3,thumb-r.x+1,6},3,enabled?2:6);
        const bool active=drag.id==s.id || hover==key;
        if(active) fluent::circle(d,pix,gc,thumb,y,12,c(6));
        fluent::circle(d,pix,gc,thumb,y,active?9:8,c(enabled?4:5));
        fluent::circle(d,pix,gc,thumb,y,4,c(enabled?3:6));
        if(focus==key && enabled) ring(r);
        text(r.x+r.w+12,y+5,std::to_string(s.volume)+"%",enabled?4:5,small,55);
        add(key,r,enabled);
    }
    void mute(const AudioSessionView& s,Rect r) {
        const auto key="mute:"+s.id; bool enabled=state.enabled(s.id);
        rounded(r,10,s.muted?2:(hover==key?6:1));
        speaker(r.x+(r.w-24)/2,r.y+(r.h-20)/2,s.muted,enabled?4:5);
        if(focus==key && enabled) ring(r);
        add(key,r,enabled);
    }
    void cancel() {
        drag.cancel();if(presenter)presenter->endGesture();if(grabbed){XUngrabPointer(d,CurrentTime);grabbed=false;}dirty=true;
    }
    void clampScroll() { offset=std::clamp(offset,0,layout().maxOffset(static_cast<int>(state.sessions.size()))); }
    void publish() {
        if(!inspect) return;
        std::ostringstream out;out<<"master="<<state.master.volume<<","<<state.master.muted<<"\noutput="<<state.selectedOutput<<"\noffset="<<offset<<"\ndrag="<<drag.id<<"\nfocus="<<focus<<"\nscenario="<<scenario<<"\n";
        out<<"live="<<(!demo)<<"\noutputpage="<<outputOffset<<"\noutputcount="<<state.outputs.size()<<"\nviewport="<<viewportHeight<<","<<viewportOffset<<"\n";
        if(presenter)out<<"status="<<presenter->serviceDetail()<<"\nmaster_status="<<presenter->detail("master")<<"\nsent_count="<<presenter->sends()<<"\n";
        for(auto& s:state.sessions)out<<s.id<<"="<<s.volume<<","<<s.muted<<"\n";
        const auto str=out.str();XChangeProperty(d,w,XInternAtom(d,"_NIGOR_MIXER_DEMO_STATE",False),XA_STRING,8,PropModeReplace,reinterpret_cast<const unsigned char*>(str.data()),static_cast<int>(str.size()));
    }
    void draw() {
        controls.clear();clampScroll();
        rounded({0,0,width,height},0,0);
        // O vidro cobre a parte visível (a vista desliza dentro de um pixmap mais alto).
        if(glassOn())glass.panel.paint(d,pix,gc,-1e9,-1e9,0,viewportOffset);
        rounded({20,24,38,38},12,1);speaker(27,33,false,3);
        text(70,43,"Mixer de Volume",4,title,width-132);
        text(70,63,"NigorOS Flow  /  Áudio",5,small,width-110);
        button("close",{width-54,26,30,30},"×");
        text(22,96,demo?"DEMONSTRAÇÃO · apenas estado local":presenter->serviceDetail(),3,small,width-40);
        rounded({22,115,width-40,137},16,7);
        rounded({20,112,width-40,137},16,1);
        speaker(38,131,state.master.muted,3);
        text(78,140,"Volume principal",4,normal,width-155);
        const auto* output=state.output();
        text(78,162,output?(output->name+(output->available?"":" · indisponível")):"Nenhum dispositivo disponível",5,small,width-160);
        mute(state.master,{width-67,125,34,34});slider(state.master,layout().masterSlider());
        text(78,235,demo?(state.master.muted?"Silenciado · volume preservado":state.master.volume==0?"Volume a zero · mute desligado":"Arraste para ajustar o volume"):presenter->detail("master"),5,small,width-112);
        text(22,278,"DISPOSITIVO DE SAÍDA",5,small,width-40);
        if(state.outputs.empty())text(24,310,demo?"Sem dispositivos nesta demonstração":"Nenhuma saída disponível",5,small,width-45);
        const int count=static_cast<int>(state.outputs.size());
        outputOffset=std::clamp(outputOffset,0,std::max(0,((count-1)/3)*3));
        const int visibleOutputs=std::min(3,count-outputOffset);
        const int outputWidth=width-40-(count>3?66:0);
        for(int i=0;i<visibleOutputs;++i){auto& o=state.outputs[static_cast<std::size_t>(outputOffset+i)];int bw=(outputWidth-6*(visibleOutputs-1))/std::max(1,visibleOutputs);button("out:"+o.id,{20+i*(bw+6),290,bw,34},o.name+(o.available?"":" ×"),state.selectedOutput==o.id,o.available);}
        if(count>3){button("output-prev",{width-80,290,26,34},"‹",false,outputOffset>0);button("output-next",{width-50,290,30,34},"›",false,outputOffset+3<count);}
        text(22,345,demo?"APLICAÇÕES":"FLUXOS DE ÁUDIO",5,small);
        const auto countText=std::to_string(state.sessions.size())+" sessões";
        text(width-22-textWidth(countText,small),345,countText,5,small);
        int visible=std::min(layout().capacity(),static_cast<int>(state.sessions.size())-offset);
        if(state.sessions.empty()){
            rounded({20,360,width-40,std::max(30,std::min(95,layout().list().h-10))},12,1);
            text(36,390,demo?"Nenhuma aplicação com áudio ativo":"Nenhum fluxo de áudio ativo",5,small,width-70);
        }
        for(int i=0;i<visible;++i){
            auto& s=state.sessions[static_cast<std::size_t>(offset+i)];int top=350+i*Layout::rowHeight;
            rounded({20,top+5,width-40,82},12,1);
            rounded({34,top+17,32,32},10,s.muted?6:0);
            if(demo)ember::icon(d,pix,gc,s.icon,42,top+24,c(s.muted?5:3));
            else speaker(38,top+22,s.muted,s.muted?5:3);
            text(78,top+30,s.name,4,normal,width-170);
            text(78,top+46,demo?(s.muted?"Silenciada":"Sessão de demonstração"):presenter->detail(s.id),5,small,width-170);
            mute(s,{width-65,top+14,32,32});slider(s,layout().sessionSlider(i));
        }
        if(static_cast<int>(state.sessions.size())>visible && layout().list().h>0){
            const auto l=layout().list();int total=static_cast<int>(state.sessions.size());
            int sh=std::max(15,l.h*std::max(1,visible)/total);
            int sy=l.y+(l.h-sh)*offset/std::max(1,layout().maxOffset(total));
            rounded({width-10,sy,3,sh},1,2);
        }
        const int fy=height-74;
        if(demo){button("scenario",{20,fy,width-132,30},std::string("Cenário: ")+mixer_demo::scenarioName(scenario));
        button("add",{width-104,fy,38,30},"+");
        button("remove",{width-58,fy,38,30},"−",false,!state.sessions.empty());
        }else{
            text(22,fy+18,"Arraste para ajustar · confirmação pelo servidor",5,small,width-40);
            text(22,fy+38,"M: mute · a saída predefinida afeta novos sons",5,small,width-40);
        }
        text(22,height-18,"Tab: foco · setas: volume · PgUp/PgDn: lista",5,small,width-40);
        const bool focusVisible=std::any_of(controls.begin(),controls.end(),[&](const auto& ct){return ct.enabled&&ct.key==focus;});
        if(!focusVisible){
            const auto old=focus;
            const auto it=std::find_if(controls.begin(),controls.end(),[&](const auto& ct){
                return ct.enabled && (old.rfind("vol:",0)==0 ? ct.key.rfind("vol:",0)==0 : ct.key=="close");
            });
            focus=it!=controls.end()?it->key:"close";
            // Draw the repaired focus on the next requested frame, never spin.
            for(const auto& ct:controls)if(ct.key==focus)ring(ct.rect);
        }
        if(height>viewportHeight){
            const auto it=std::find_if(controls.begin(),controls.end(),[&](const auto& ct){return ct.enabled&&ct.key==focus;});
            if(revealFocus&&it!=controls.end()){
                if(it->rect.y<80)viewportOffset=0; // Reveal the complete header with Close.
                else viewportOffset=std::clamp(viewportOffset,it->rect.y+it->rect.h-viewportHeight,std::max(it->rect.y,it->rect.y+it->rect.h-viewportHeight));
            }
        }
        revealFocus=false;viewportOffset=std::clamp(viewportOffset,0,height-viewportHeight);
        publish();XCopyArea(d,pix,w,gc,0,viewportOffset,static_cast<unsigned>(width),static_cast<unsigned>(viewportHeight),0,0);XFlush(d);dirty=false;
    }
    void activate(const std::string& key) {
        if(key=="close"){running=false;return;}
        if(key.rfind("mute:",0)==0){const auto id=key.substr(5);if(state.toggleMute(id)&&presenter)presenter->mute(id,state.find(id)->muted);}
        else if(key.rfind("out:",0)==0){if(demo)state.selectOutput(key.substr(4));else presenter->select(key.substr(4));}
        else if(key=="output-prev")outputOffset=std::max(0,outputOffset-3);
        else if(key=="output-next")outputOffset+=3;
        else if(key=="scenario"){cancel();scenario=(scenario+1)%7;state=mixer_demo::make(scenario);offset=0;focus="scenario";}
        else if(key=="add") { if(state.sessions.size()<256)state.sessions.push_back({"local-"+std::to_string(++serial),"Aplicação local "+std::to_string(serial),50,false,true,serial%8}); }
        else if(key=="remove" && !state.sessions.empty()){cancel();state.remove(state.sessions.back().id);clampScroll();}
        dirty=true;
    }
    void key(XKeyEvent e) {
        revealFocus=true;
        const auto sym=XLookupKeysym(&e,0);
        if(sym==XK_Escape){if(grabbed)cancel();else running=false;return;}
        if(sym==XK_Tab){
            std::vector<std::string> keys;for(auto& c:controls)if(c.enabled)keys.push_back(c.key);
            auto it=std::find(keys.begin(),keys.end(),focus);int i=it==keys.end()?-1:static_cast<int>(it-keys.begin());
            if(!keys.empty())focus=keys[static_cast<std::size_t>((i+((e.state&ShiftMask)?-1:1)+static_cast<int>(keys.size()))%static_cast<int>(keys.size()))];
        }else if(sym==XK_Page_Down||sym==XK_Page_Up){cancel();offset+=(sym==XK_Page_Down?1:-1)*std::max(1,layout().capacity());clampScroll();}
        else if(focus.rfind("vol:",0)==0){
            const auto id=focus.substr(4);auto* s=state.find(id);
            if(s){
                const int previousVolume=s->volume;const bool previousMute=s->muted;
                if(sym==XK_Left||sym==XK_Down)state.setVolume(id,s->volume-1);
                if(sym==XK_Right||sym==XK_Up)state.setVolume(id,s->volume+1);
                if(sym==XK_Home)state.setVolume(id,0);
                if(sym==XK_End)state.setVolume(id,100);
                if(sym==XK_space||sym==XK_m)state.toggleMute(id);
                if(presenter){if(s->volume!=previousVolume)presenter->volume(id,s->volume);if(s->muted!=previousMute)presenter->mute(id,s->muted);}
            }
        }else if(sym==XK_Return||sym==XK_space)activate(focus);
        dirty=true;
    }
    void press(XButtonEvent e) {
        e.y+=viewportOffset;
        if((e.button==Button4||e.button==Button5)&&height>viewportHeight&&!grabbed&&
           ((e.button==Button5&&viewportOffset<height-viewportHeight)||(e.button==Button4&&viewportOffset>0))){
            viewportOffset=std::clamp(viewportOffset+(e.button==Button4?-40:40),0,height-viewportHeight);dirty=true;return;
        }
        if(e.button==Button4||e.button==Button5){if(!drag.id.empty())return;if(e.y>=290&&e.y<324&&state.outputs.size()>3){outputOffset+=e.button==Button4?-3:3;dirty=true;return;}if(layout().list().contains(e.x,e.y)){offset+=e.button==Button4?-1:1;clampScroll();dirty=true;}return;}
        if(e.button!=Button1)return;
        XSetInputFocus(d,w,RevertToParent,e.time);
        for(const auto& control:controls)if(control.rect.contains(e.x,e.y)){
            if(!control.enabled)return;
            const auto key=control.key;const auto rect=control.rect;focus=key;
            if(key.rfind("vol:",0)==0){
                // Never enter the gesture if X11 refused ownership of the pointer.
                const int grabResult=XGrabPointer(d,w,False,PointerMotionMask|ButtonReleaseMask,GrabModeAsync,GrabModeAsync,None,hand,e.time);
                if(grabResult==GrabSuccess){
                    grabbed=drag.begin(state,key.substr(4),rect,e.x);
                    if(!grabbed)XUngrabPointer(d,e.time);
                    else if(presenter&&!presenter->beginGesture(key.substr(4)))cancel();
                }
            }else activate(key);
            dirty=true;break;
        }
    }
    void resize(int nw,int nh) {
        cancel();width=std::max(1,nw);viewportHeight=std::max(1,nh);height=std::max(540,viewportHeight);
        viewportOffset=std::clamp(viewportOffset,0,height-viewportHeight);
        if(xd)XftDrawDestroy(xd);
        if(pix)XFreePixmap(d,pix);
        pix=XCreatePixmap(d,w,static_cast<unsigned>(width),static_cast<unsigned>(height),static_cast<unsigned>(DefaultDepth(d,DefaultScreen(d))));
        xd=XftDrawCreate(d,pix,DefaultVisual(d,DefaultScreen(d)),DefaultColormap(d,DefaultScreen(d)));
        fluent::roundWindow(d,w,width,viewportHeight,16);dirty=true;
    }
    bool revealFocus=false;
    bool anchorAt(const mixer_anchor::Anchor& anchor,bool mapped) {
        const auto placement=mixer_anchor::place(anchor,mixer_anchor::monitors(d),520,760,
                                                  mixer_anchor::workArea(d));
        if(!placement){std::cerr<<"Não existe área visível para ancorar o mixer\n";return false;}
        const auto p=*placement;
        XSizeHints hints{};hints.flags=PMinSize|PPosition|USPosition;
        hints.min_width=std::min(320,p.w);hints.min_height=std::min(540,p.h);
        hints.x=p.x;hints.y=p.y;hints.width=p.w;hints.height=p.h;
        XSetWMNormalHints(d,w,&hints);
        if(mapped){
            // A maximized owner must restore before the WM handles its new
            // ConfigureRequest. No global WM rule or override_redirect needed.
            XEvent event{};event.xclient.type=ClientMessage;event.xclient.window=w;
            event.xclient.message_type=XInternAtom(d,"_NET_WM_STATE",False);event.xclient.format=32;
            event.xclient.data.l[0]=0;
            event.xclient.data.l[1]=XInternAtom(d,"_NET_WM_STATE_MAXIMIZED_VERT",False);
            event.xclient.data.l[2]=XInternAtom(d,"_NET_WM_STATE_MAXIMIZED_HORZ",False);
            XSendEvent(d,DefaultRootWindow(d),False,SubstructureNotifyMask|SubstructureRedirectMask,&event);
        }
        if(p.w!=width||p.h!=viewportHeight)resize(p.w,p.h);
        XMoveResizeWindow(d,w,p.x,p.y,static_cast<unsigned>(p.w),static_cast<unsigned>(p.h));
        return true;
    }
public:
    int run(int argc,char** argv) {
        for(int i=1;i<argc;++i){
            std::string a=argv[i];if(a=="--inspect")inspect=true;
            else if(a=="--demo")demo=true;
            else if(a=="--live")demo=false;
            else if(a=="--anchor" && i+5<argc){
                if(origin){std::cerr<<"Âncora duplicada\n";return 2;}
                origin=mixer_anchor::parse(argv[i+1],argv[i+2],argv[i+3],argv[i+4],argv[i+5]);
                if(!origin){std::cerr<<"Âncora inválida\n";return 2;}i+=5;
            }
            else if(a=="--scenario" && i+1<argc){try{scenario=std::stoi(argv[++i]);}catch(...){return 2;}if(scenario<0||scenario>6)return 2;}
            else {std::cerr<<"Usage: nigor-mixer-flow [--live|--demo] [--inspect] [--scenario 0..6]\n";return 2;}
        }
        d=XOpenDisplay(nullptr);if(!d){std::cerr<<"Sem servidor X11\n";return 1;}
        mixer_instance::Instance instance;
        const auto ownership=instance.acquire(d,demo,origin?&*origin:nullptr);
        if(ownership!=mixer_instance::Instance::Result::Primary){
            XCloseDisplay(d);
            if(ownership==mixer_instance::Instance::Result::Forwarded)return 0;
            std::cerr<<"Não foi possível coordenar a instância do mixer\n";return 1;
        }
        if(demo)state=mixer_demo::make(scenario);
        else {audioPort=std::make_unique<mixer_live::AudioPort>();presenter=std::make_unique<mixer_live::Presenter>(*audioPort);state=presenter->view();}
        const int screen=DefaultScreen(d);auto visual=DefaultVisual(d,screen);auto cmap=DefaultColormap(d,screen);
        if(!applyTheme())return 1;
        nigor_appearance::subscribe(d);
        normal=XftFontOpenName(d,screen,"sans:size=11");small=XftFontOpenName(d,screen,"sans:size=9");title=XftFontOpenName(d,screen,"sans:bold:size=17");
        if(!normal||!small||!title){std::cerr<<"Fonte indisponível\n";return 1;}
        w=XCreateSimpleWindow(d,RootWindow(d,screen),80,40,static_cast<unsigned>(width),static_cast<unsigned>(height),0,c(0),c(0));
        XStoreName(d,w,demo?"NigorOS — Mixer de Volume [DEMONSTRAÇÃO]":"NigorOS — Mixer de Volume");
        XClassHint cls{const_cast<char*>(demo?"nigor-mixer-demo":"nigor-mixer"),const_cast<char*>(demo?"NigorMixerDemo":"NigorMixer")};XSetClassHint(d,w,&cls);
        unsigned long motif[]={2,0,0,0,0};auto ma=XInternAtom(d,"_MOTIF_WM_HINTS",False);XChangeProperty(d,w,ma,ma,32,PropModeReplace,reinterpret_cast<unsigned char*>(motif),5);
        XSizeHints hints{};hints.flags=PMinSize;hints.min_width=320;hints.min_height=540;XSetWMNormalHints(d,w,&hints);
        wmDelete=XInternAtom(d,"WM_DELETE_WINDOW",False);XSetWMProtocols(d,w,&wmDelete,1);
        XSelectInput(d,w,ExposureMask|StructureNotifyMask|ButtonPressMask|ButtonReleaseMask|PointerMotionMask|KeyPressMask|FocusChangeMask|LeaveWindowMask);
        gc=XCreateGC(d,w,0,nullptr);hand=XCreateFontCursor(d,XC_sb_h_double_arrow);arrow=XCreateFontCursor(d,XC_left_ptr);
        resize(width,height);
        if(origin&&!anchorAt(*origin,false)){XCloseDisplay(d);return 1;}
        XMapWindow(d,w);
        while(running){
            if(presenter)pump();
            if(glass.due(d,w))dirty=true;   // vidro refeito: desenha já, antes de voltar a esperar
            if(dirty)draw();
            if(audioPort&&!XPending(d)){
                auto ms=presenter->waitMs(nowMs());
                const int gw=glass.wait();
                if(gw>=0&&(ms<0||gw<ms))ms=gw;
                audioPort->wait(ConnectionNumber(d),ms);continue;
            }
            if(glass.wait()>=0&&!XPending(d)){pollfd pf{ConnectionNumber(d),POLLIN,0};poll(&pf,1,glass.wait());continue;}
            XEvent e{};XNextEvent(d,&e);
            glass.event(e);
            if(e.type==MotionNotify) while(XPending(d)){
                XEvent next{};XPeekEvent(d,&next);
                if(next.type!=MotionNotify || next.xmotion.window!=w)break;
                XNextEvent(d,&e);
            }
            if(nigor_appearance::changed(d,e)){applyTheme();continue;}
            switch(e.type){
                case Expose:dirty=true;break;
                case ConfigureNotify:if(e.xconfigure.window==w){glass.moved();if(e.xconfigure.width!=width||e.xconfigure.height!=viewportHeight)resize(e.xconfigure.width,e.xconfigure.height);}break;
                case ButtonPress:press(e.xbutton);break;
                case MotionNotify:
                    if(grabbed){if(!(e.xmotion.state&Button1Mask))cancel();else {if(drag.motion(state,e.xmotion.x)&&presenter)presenter->volume(drag.id,state.find(drag.id)->volume);if(drag.id.empty())cancel();dirty=true;}}
                    else {std::string next;for(auto& ct:controls)if(ct.enabled&&ct.rect.contains(e.xmotion.x,e.xmotion.y+viewportOffset)){next=ct.key;break;}if(next!=hover){hover=next;XDefineCursor(d,w,hover.rfind("vol:",0)==0?hand:arrow);dirty=true;}}
                    break;
                case ButtonRelease:if(e.xbutton.button==Button1){if(grabbed&&drag.motion(state,e.xbutton.x)&&presenter)presenter->volume(drag.id,state.find(drag.id)->volume);cancel();}break;
                case LeaveNotify:if(!grabbed&&!hover.empty()){hover.clear();dirty=true;}break;
                case KeyPress:key(e.xkey);break;
                case FocusOut:
                    if(e.xfocus.mode!=NotifyGrab && e.xfocus.mode!=NotifyUngrab){
                        // A queued PointerRoot->self transition may contain a
                        // stale FocusOut after ButtonPress assigned focus here.
                        Window actualFocus=None;int revert=0;XGetInputFocus(d,&actualFocus,&revert);
                        if(actualFocus!=w)cancel();
                    }
                    break;
                case UnmapNotify:if(e.xunmap.window==w)cancel();break;
                case ClientMessage:
                    {mixer_anchor::Anchor requested;
                    if(instance.activation(e,&requested)){
                        if(requested.valid())anchorAt(requested,true);
                        mixer_instance::Instance::activate(d,w);
                    }
                    else if(e.xclient.window==w && e.xclient.message_type==XInternAtom(d,"WM_PROTOCOLS",False) &&
                            e.xclient.format==32 && static_cast<Atom>(e.xclient.data.l[0])==wmDelete)running=false;
                    break;}
                default:break;
            }
        }
        cancel();XftDrawDestroy(xd);XFreePixmap(d,pix);XFreeGC(d,gc);
        XFreeCursor(d,hand);XFreeCursor(d,arrow);
        XftFontClose(d,normal);XftFontClose(d,small);XftFontClose(d,title);
        for(auto& col:colors)XftColorFree(d,visual,cmap,&col);
        XDestroyWindow(d,w);XCloseDisplay(d);return 0;
    }
};
}
int main(int argc,char** argv){Frontend app;return app.run(argc,argv);}

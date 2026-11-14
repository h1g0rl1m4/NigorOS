#pragma once
#include "mixer_view.h"
// The only data provider shipped in this prototype. These are fictional sessions.
// Future integration supplies ViewState snapshots and handles explicit actions;
// it must not turn rendering or hover into an audio operation.
namespace mixer_demo {
inline mixer_view::ViewState make(int scenario=0) {
    mixer_view::ViewState s;
    s.outputs={{"speakers","Altifalantes",true},{"headphones","Auscultadores",true},{"hdmi","HDMI",true}};
    s.selectedOutput="speakers";
    s.sessions={{"chromium","Chromium",75,false,true,1},{"music","Música",45,false,true,4},
                {"player","Leitor de vídeo",30,true,true,6}};
    if (scenario==1) s.sessions.clear();
    if (scenario==2) { s.outputs.clear(); s.selectedOutput.clear(); }
    if (scenario==3) s.outputs[0].available=false;
    if (scenario==4) s.master.volume=0;
    if (scenario==5) s.master.muted=true;
    if (scenario==6) for(int i=0;i<24;++i)
        s.sessions.push_back({"extra-"+std::to_string(i),"Aplicação "+std::to_string(i+1),40+i%6*10,false,true,i%8});
    return s;
}
inline const char* scenarioName(int n) {
    constexpr const char* names[]={"Normal","Sem aplicações","Sem dispositivos","Saída indisponível","Volume zero","Silenciado","Lista extensa"};
    return names[n%7];
}
}

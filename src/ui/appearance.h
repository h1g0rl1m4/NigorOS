#pragma once
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <array>
#include <cstdlib>
#include <fstream>
#include <string>

// Shared user preference and session-local change notification. No daemon,
// process-name matching, or polling is needed to repaint an open window.
namespace nigor_appearance {
inline std::string trim(const std::string& value) {
    const auto first=value.find_first_not_of(" \t\r\n");
    return first==std::string::npos ? "" : value.substr(first,value.find_last_not_of(" \t\r\n")-first+1);
}
inline std::string configPath() {
    const char* config=std::getenv("XDG_CONFIG_HOME");
    if(config && config[0]=='/')return std::string(config)+"/nigor/settings.conf";
    const char* home=std::getenv("HOME");
    return std::string(home?home:"")+"/.config/nigor/settings.conf";
}
inline std::string userPath() {
    const char* overridePath=std::getenv("NIGOR_USER_CONF");
    return overridePath&&*overridePath ? overridePath : configPath();
}
inline std::string setting(const std::string& section,const std::string& key) {
    const char* local=std::getenv("NIGOR_LOCAL");
    const std::string system=local&&*local ? std::string(local)+"/etc/nigor/settings.conf" : "/nigor/etc/nigor/settings.conf";
    std::string value;
    for(const auto& path:std::array<std::string,3>{system,configPath(),userPath()}) {
        std::ifstream file(path);
        std::string line,current;
        while(std::getline(file,line)) {
            line=trim(line);
            if(line.empty() || line[0]=='#' || line[0]==';')continue;
            if(line[0]=='[') {const auto end=line.find(']');current=end==std::string::npos?"":trim(line.substr(1,end-1));continue;}
            const auto equal=line.find('=');
            if(current==section && equal!=std::string::npos && trim(line.substr(0,equal))==key)value=trim(line.substr(equal+1));
        }
    }
    return value;
}
inline bool light() {return setting("appearance","theme")=="light";}
inline Atom atom(Display* display) {return XInternAtom(display,"_NIGOR_SETTINGS_CHANGED",False);}
inline void subscribe(Display* display) {
    XWindowAttributes attrs{};
    const Window root=DefaultRootWindow(display);
    if(XGetWindowAttributes(display,root,&attrs))XSelectInput(display,root,attrs.your_event_mask|PropertyChangeMask);
}
inline void notify(Display* display) {
    // Replacing a property generates PropertyNotify even when its value is unchanged.
    const unsigned long version=1;
    XChangeProperty(display,DefaultRootWindow(display),atom(display),XA_CARDINAL,32,PropModeReplace,reinterpret_cast<const unsigned char*>(&version),1);
    XFlush(display);
}
inline bool changed(Display* display,const XEvent& event) {
    return event.type==PropertyNotify && event.xproperty.window==DefaultRootWindow(display) && event.xproperty.atom==atom(display);
}
inline const std::array<const char*,11>& panel(bool isLight) {
    static const std::array<const char*,11> dark={"#141014","#24171D","#9B284D","#C64A70","#F5F0F2","#A99AA1","#39232E","#100C10","#3A2833","#E4737C","#E0A96A"};
    // Active surfaces use a pale rose so the common dark foreground stays legible.
    static const std::array<const char*,11> day={"#F8F4F6","#FFFFFF","#E6BDCC","#8F294C","#251B20","#5E4E57","#EADFE5","#EDE4E9","#B5A1AC","#A51D35","#805500"};
    return isLight?day:dark;
}
}

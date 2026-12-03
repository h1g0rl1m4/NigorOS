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
// Alto contraste (acessibilidade): light() lê o tema e deixa o resultado aqui; tokens() usa-o.
// Todos os componentes chamam tokens(light()), por isso o tema é lido uma só vez por pintura.
inline bool& highContrast() {static bool on=false;return on;}
inline bool light() {
    const std::string theme=setting("appearance","theme");
    highContrast()=theme=="contraste";
    return theme=="light";
}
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
// ---- Tokens de desenho: a única fonte de cores, raios e espaçamentos ----
// "Seda sobre laca": laca mate preto-ameixa, uma luz de cima (sheen), e o
// carmesim como fita que marca estado. Ver REDESIGN.md.
struct Tokens {
    const char* bg;          // fundo (barra, área de trabalho sem imagem)
    const char* surface;     // superfície (painel, menu, barra de título)
    const char* raised;      // superfície elevada / sob o cursor
    const char* sunken;      // rebaixado (carris, campos)
    const char* outline;     // contorno e separadores
    const char* text;
    const char* textDim;     // texto secundário
    const char* accentFill;  // preenchimento de estado ativo (texto por cima = text)
    const char* accent;      // a fita: foco, seleção, glifos (não é cor de texto corrido)
    const char* error;
    const char* warn;
    const char* sheen;       // fio de luz no topo das superfícies elevadas
};
namespace redVelvet {
inline constexpr char obsidian[] = "#100B10", velvet[] = "#191116", elevated[] = "#26151E";
inline constexpr char burgundy[] = "#57172E", red[] = "#A91F45", crimson[] = "#D52C55";
inline constexpr char glow[] = "#FF5478", white[] = "#F5EDF0", rose[] = "#C3ADB6";
}
inline constexpr char interfaceFamily[] = "Noto Sans,sans";
inline constexpr char monoFamily[] = "Noto Sans Mono,monospace";
constexpr int secondaryTextSize(int body) { return std::max(10, body - 2); }
constexpr int headingTextSize(int body) { return body + 4; }

inline const Tokens& tokens(bool isLight) {
    // Preto e branco puros, com a fita num rosa vivo: contraste AA/AAA em todo o texto.
    static const Tokens contrast={"#000000","#0A0A0A","#262626","#000000","#FFFFFF","#FFFFFF","#E8E8E8",
                                  "#A3003C","#FF6B9A","#FF7A7A","#FFD166","#FFFFFF"};
    if(highContrast())return contrast;
    static const Tokens dark{redVelvet::obsidian, redVelvet::velvet, redVelvet::elevated, "#0B080D",
                             "#542E40", redVelvet::white, redVelvet::rose, redVelvet::red, redVelvet::glow,
                             "#FF8095", "#E8AE72", "#61354B"};
    // No claro, o estado ativo é um rosa-pálido para o texto escuro continuar legível.
    static const Tokens day={"#F8F4F6","#FFFFFF","#EADFE5","#EDE4E9","#B5A1AC","#251B20","#5E4E57",
                             "#E6BDCC","#8F294C","#A51D35","#805500","#FFFFFF"};
    return isLight?day:dark;
}
// ---- Movimento: o mesmo ritmo em todo o sistema ----
// [appearance] motion = normal | reduced | off ("false" = off, por compatibilidade);
// o perfil gráfico «desempenho» desliga também. Durações (ms) escolhidas dentro do
// intervalo medido nas demonstrações do LunariaOS (transições de 133 a 650 ms,
// docs/research/lunariaos/analysis/medicao-animacoes.txt): rápido para abrir e
// fechar o que se usa muitas vezes, base para painéis, lento só para o que muda o
// contexto (área de trabalho, vista geral).
enum class Motion { Normal, Reduced, Off };
inline Motion motion() {
    const std::string v = setting("appearance", "motion"), g = setting("appearance", "graphics");
    if (v == "off" || v == "false" || g == "desempenho") return Motion::Off;
    if (v == "reduced" || v == "reduzido") return Motion::Reduced;
    return Motion::Normal;
}
constexpr int kMotionFast = 140, kMotionBase = 220, kMotionSlow = 320;   // ms
// Reduzido: metade do tempo e sem mola; desligado: 0 (salta para o fim).
inline int motionMs(int ms, Motion m) { return m == Motion::Off ? 0 : m == Motion::Reduced ? ms / 2 : ms; }
inline double easeOutCubic(double t) { t = t < 0 ? 0 : t > 1 ? 1 : t; return 1 - (1 - t) * (1 - t) * (1 - t); }
inline double easeInCubic(double t) { t = t < 0 ? 0 : t > 1 ? 1 : t; return t * t * t; }
// Mola amortecida: começa em 1 + amp, oscila e assenta em 1 (a lente do vidro a assentar).
inline double springSettle(double t, double amp = 1.2) {
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    return 1 + amp * __builtin_exp(-6 * t) * __builtin_cos(10 * t) * (1 - t);
}

// Escalas partilhadas (px). Raio: reto / controlos / painéis e menus.
constexpr int r0=0, r1=4, r2=8;
constexpr int s1=4, s2=8, s3=12, s4=16, s5=24;
// Contraste WCAG 2.x entre duas cores "#RRGGBB" (1..21).
inline double luminance(const char* hex) {
    double sum=0; const double weight[3]={0.2126,0.7152,0.0722};
    for(int i=0;i<3;++i) {
        const double c=std::strtol(std::string(hex+1+2*i,2).c_str(),nullptr,16)/255.0;
        sum+=weight[i]*(c<=0.03928 ? c/12.92 : __builtin_pow((c+0.055)/1.055,2.4));
    }
    return sum;
}
inline double contrast(const char* a,const char* b) {
    const double x=luminance(a),y=luminance(b);
    return ((x>y?x:y)+0.05)/((x>y?y:x)+0.05);
}
// Ordem histórica dos painéis de som e rede (não recompiláveis): não alterar.
inline const std::array<const char*,11>& panel(bool isLight) {
    static const auto make=[](const Tokens& t) {
        return std::array<const char*,11>{t.bg,t.surface,t.accentFill,t.accent,t.text,t.textDim,
                                          t.raised,t.sunken,t.outline,t.error,t.warn};
    };
    static const std::array<const char*,11> dark=make(tokens(false)),day=make(tokens(true));
    return isLight?day:dark;
}
}

// nigor-display — modos do segundo ecrã do NigorOS.
//
// Modos ([display] mode no settings.conf):
//   computador  só o ecrã do computador (o externo desliga-se)
//   duplicar    o externo mostra o mesmo que o do computador (espelhar)
//   estender    o externo continua o ambiente à direita
//   segundo     só o ecrã externo (o do computador desliga-se)
// Sem ecrã externo ligado aplica-se sempre "computador": nunca fica tudo apagado.
//
// uso: nigor-display apply        aplica o modo guardado
//      nigor-display next         passa ao modo seguinte, guarda-o e avisa (Super+P)
//      nigor-display watch        aplica e fica a ouvir: um cabo ligado ou desligado reaplica
//      nigor-display plan [MODO]  só mostra os ecrãs e o comando xrandr, sem mudar nada
//      nigor-display --selftest   decisão dos modos, sem X
// Aplica com o xrandr (sem shell); a decisão é pura e testada.
#include <X11/Xlib.h>
#include <X11/extensions/Xrandr.h>

#include "appearance.h"

#include <algorithm>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace {

const std::vector<std::string> kModes = {"computador", "duplicar", "estender", "segundo"};

// `active`: já tem imagem (CRTC atribuído). Um ecrã ativo mantém a resolução que tem.
struct Output { std::string name; bool connected = false; int w = 0, h = 0; bool active = false; };

bool internalName(const std::string& n) {
    return n.rfind("eDP", 0) == 0 || n.rfind("LVDS", 0) == 0 || n.rfind("DSI", 0) == 0;
}

// Argumentos do xrandr para o modo pedido. O primeiro ecrã ligado interno é o
// "do computador"; sem interno, o primeiro ligado faz esse papel.
std::vector<std::string> plan(std::string mode, const std::vector<Output>& outs) {
    const Output* pc = nullptr;
    const Output* ext = nullptr;
    for (const Output& o : outs)
        if (o.connected && internalName(o.name) && !pc) pc = &o;
    for (const Output& o : outs) {
        if (!o.connected) continue;
        if (!pc) { pc = &o; continue; }
        if (&o != pc && !ext) ext = &o;
    }
    std::vector<std::string> a;
    if (!pc) return a;                                   // nada ligado: não mexer
    if (!ext || std::find(kModes.begin(), kModes.end(), mode) == kModes.end()) mode = "computador";
    auto out = [&](const Output& o) { a.push_back("--output"); a.push_back(o.name); };
    // Ligar como principal sem mexer na resolução que o utilizador escolheu.
    auto main = [&](const Output& o) {
        out(o);
        if (!o.active) a.push_back("--auto");
        a.push_back("--primary");
    };
    if (mode == "computador") {
        main(*pc);
        if (ext) { out(*ext); a.push_back("--off"); }
    } else if (mode == "duplicar") {
        main(*pc);
        // O externo mostra a imagem do computador, escalada se a resolução diferir.
        out(*ext); a.insert(a.end(), {"--auto", "--same-as", pc->name});
        if (pc->w > 0 && pc->h > 0) { a.push_back("--scale-from"); a.push_back(std::to_string(pc->w) + "x" + std::to_string(pc->h)); }
    } else if (mode == "estender") {
        main(*pc);
        out(*ext); a.insert(a.end(), {"--auto", "--right-of", pc->name});
    } else {   // segundo
        main(*ext);
        out(*pc); a.push_back("--off");
    }
    // Outros ecrãs externos ligados ficam desligados.
    for (const Output& o : outs)
        if (o.connected && &o != pc && &o != ext) { out(o); a.push_back("--off"); }
    return a;
}

std::string nextMode(const std::string& mode) {
    const auto it = std::find(kModes.begin(), kModes.end(), mode);
    return it == kModes.end() || it + 1 == kModes.end() ? kModes[0] : *(it + 1);
}

int selftest() {
    int failures = 0;
    auto check = [&](bool ok, const char* what) { if (!ok) { ++failures; std::printf("FALHA: %s\n", what); } };
    auto join = [](const std::vector<std::string>& v) { std::string s; for (auto& x : v) s += (s.empty() ? "" : " ") + x; return s; };
    const std::vector<Output> solo = {{"eDP-1", true, 1920, 1080}, {"HDMI-1", false}, {"DP-1", false}};
    const std::vector<Output> dois = {{"eDP-1", true, 1920, 1080}, {"HDMI-1", true, 2560, 1440}, {"DP-1", false}};
    for (const std::string& m : kModes)
        check(join(plan(m, solo)) == "--output eDP-1 --auto --primary", "sem externo: sempre só o computador");
    check(join(plan("computador", dois)) == "--output eDP-1 --auto --primary --output HDMI-1 --off", "computador");
    check(join(plan("duplicar", dois)) ==
          "--output eDP-1 --auto --primary --output HDMI-1 --auto --same-as eDP-1 --scale-from 1920x1080", "duplicar");
    check(join(plan("estender", dois)) ==
          "--output eDP-1 --auto --primary --output HDMI-1 --auto --right-of eDP-1", "estender");
    check(join(plan("segundo", dois)) == "--output HDMI-1 --auto --primary --output eDP-1 --off", "segundo");
    check(join(plan("lixo", dois)) == join(plan("computador", dois)), "modo desconhecido = computador");
    check(plan("estender", {{"HDMI-1", false}}).empty(), "nada ligado: não mexe");
    const std::vector<Output> secretaria = {{"DP-1", true, 1920, 1080}, {"HDMI-1", true, 1280, 1024}};
    check(join(plan("segundo", secretaria)) == "--output HDMI-1 --auto --primary --output DP-1 --off",
          "sem ecrã interno: o primeiro ligado faz de computador");
    check(join(plan("computador", {{"eDP-1", true, 1920, 1080, true}})) == "--output eDP-1 --primary",
          "ecrã já ligado mantém a resolução escolhida");
    check(nextMode("computador") == "duplicar" && nextMode("segundo") == "computador" && nextMode("") == "computador",
          "Super+P roda os modos");
    std::printf("display selftest: %d falhas\n", failures);
    return failures ? 1 : 0;
}

std::vector<Output> outputs(Display* d) {
    std::vector<Output> out;
    XRRScreenResources* res = XRRGetScreenResourcesCurrent(d, DefaultRootWindow(d));
    if (!res) return out;
    for (int i = 0; i < res->noutput; ++i) {
        XRROutputInfo* info = XRRGetOutputInfo(d, res, res->outputs[i]);
        if (!info) continue;
        Output o{info->name, info->connection == RR_Connected};
        o.active = info->crtc != 0;
        if (o.connected && info->nmode > 0)   // modo preferido = o primeiro da lista
            for (int m = 0; m < res->nmode; ++m)
                if (res->modes[m].id == info->modes[0]) { o.w = (int)res->modes[m].width; o.h = (int)res->modes[m].height; }
        out.push_back(o);
        XRRFreeOutputInfo(info);
    }
    XRRFreeScreenResources(res);
    return out;
}

bool run(const std::vector<std::string>& args) {
    if (args.empty()) return true;
    std::vector<char*> argv{const_cast<char*>("xrandr")};
    for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);
    const pid_t pid = fork();
    if (pid == 0) { execvp("xrandr", argv.data()); _exit(127); }
    int status = 0;
    if (pid < 0 || waitpid(pid, &status, 0) < 0) return false;
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

std::string savedMode() { return nigor_appearance::setting("display", "mode"); }

// Grava [display] mode na camada do utilizador, sem tocar no resto do ficheiro.
bool saveMode(const std::string& mode) {
    const std::string path = nigor_appearance::userPath();
    std::ifstream in(path);
    std::vector<std::string> lines;
    for (std::string l; std::getline(in, l);) lines.push_back(l);
    bool inSection = false, done = false;
    size_t sectionEnd = lines.size();
    bool found = false;
    for (size_t i = 0; i < lines.size() && !done; ++i) {
        const std::string t = nigor_appearance::trim(lines[i]);
        if (!t.empty() && t[0] == '[') {
            if (inSection) { sectionEnd = i; break; }
            inSection = t == "[display]";
            if (inSection) found = true;
            continue;
        }
        if (inSection && t.rfind("mode", 0) == 0 && t.find('=') != std::string::npos &&
            nigor_appearance::trim(t.substr(0, t.find('='))) == "mode") {
            lines[i] = "mode=" + mode;
            done = true;
        }
    }
    if (!done) {
        if (found) lines.insert(lines.begin() + (long)sectionEnd, "mode=" + mode);
        else { lines.push_back(""); lines.push_back("[display]"); lines.push_back("mode=" + mode); }
    }
    const std::string tmp = path + ".tmp";
    {
        std::ofstream out(tmp);
        for (const auto& l : lines) out << l << "\n";
        if (!out) return false;
    }
    return std::rename(tmp.c_str(), path.c_str()) == 0;
}

std::string label(const std::string& mode) {
    if (mode == "duplicar") return "Ecrã: duplicar";
    if (mode == "estender") return "Ecrã: estender";
    if (mode == "segundo") return "Ecrã: só o segundo ecrã";
    return "Ecrã: só o ecrã do computador";
}

void toast(const std::string& text) {
    const char* local = std::getenv("NIGOR_LOCAL");
    const std::string bin = std::string(local && *local ? local : "/nigor") + "/bin/nigor-toast";
    if (fork() == 0) { execl(bin.c_str(), bin.c_str(), text.c_str(), static_cast<char*>(nullptr)); _exit(127); }
}

std::string connectedKey(const std::vector<Output>& outs) {
    std::string k;
    for (const auto& o : outs) if (o.connected) k += o.name + ";";
    return k;
}

}  // namespace

int main(int argc, char** argv) {
    const std::string cmd = argc > 1 ? argv[1] : "";
    if (cmd == "--selftest") return selftest();
    if (cmd != "apply" && cmd != "next" && cmd != "watch" && cmd != "plan") {
        std::fprintf(stderr, "uso: nigor-display apply|next|watch|plan [MODO]|--selftest\n");
        return 2;
    }
    Display* d = XOpenDisplay(nullptr);
    if (!d) return 1;
    if (cmd == "apply") return run(plan(savedMode(), outputs(d))) ? 0 : 1;
    if (cmd == "plan") {
        const auto outs = outputs(d);
        for (const auto& o : outs)
            std::printf("%-10s %s %dx%d\n", o.name.c_str(), o.connected ? "ligado " : "desligado", o.w, o.h);
        const std::string mode = argc > 2 ? argv[2] : savedMode();
        std::printf("modo %s ->", mode.empty() ? "(predefinido)" : mode.c_str());
        for (const auto& a : plan(mode, outs)) std::printf(" %s", a.c_str());
        std::printf("\n");
        return 0;
    }
    if (cmd == "next") {
        const auto outs = outputs(d);
        int connected = 0;
        for (const auto& o : outs) connected += o.connected;
        if (connected < 2) { toast("Não há segundo ecrã ligado"); return 0; }
        const std::string mode = nextMode(savedMode());
        saveMode(mode);
        nigor_appearance::notify(d);
        const bool ok = run(plan(mode, outs));
        toast(ok ? label(mode) : "Não foi possível mudar o modo do ecrã");
        return ok ? 0 : 1;
    }
    // watch: aplica agora e sempre que muda o conjunto de ecrãs ligados.
    int event = 0, error = 0;
    if (!XRRQueryExtension(d, &event, &error)) return 1;
    XRRSelectInput(d, DefaultRootWindow(d), RROutputChangeNotifyMask);
    signal(SIGCHLD, SIG_IGN);   // os avisos lançados não ficam zombies
    std::string last = connectedKey(outputs(d));
    // No arranque só há algo a fazer com um segundo ecrã ligado.
    int connected = 0;
    for (const auto& o : outputs(d)) connected += o.connected;
    if (connected > 1) run(plan(savedMode(), outputs(d)));
    for (;;) {
        XEvent e;
        XNextEvent(d, &e);
        if (e.type != event + RRNotify) continue;
        usleep(800000);   // o cabo assenta: vários eventos chegam juntos
        while (XPending(d)) XNextEvent(d, &e);
        const auto outs = outputs(d);
        const std::string now = connectedKey(outs);
        if (now == last) continue;   // mudança feita por nós (modo, resolução): ignorar
        last = now;
        run(plan(savedMode(), outs));
    }
}

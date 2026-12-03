#include "../ui/display_geometry.h"
#include "../ui/appearance.h"
// nigor-settings — reconstrução comportamental (RE) de settings.cpp.
// Mapa: buildPages/buildTheme/colorList/colorPopupRect/colorPopupHit/
// drawAll/drawStr/hexColor/getLocalBin + rótulos UI extraídos do ELF.
// Editor de configuração em camadas: lê sistema+utilizador, grava APENAS no
// ficheiro do utilizador (sem sudo), com gravacao atomica e erros explicitos.
// --selftest: round-trip headless de config (sem X). --probe: mapeia e sai.
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include "ember.h"
#include "text.h"
#include "glass.h"
#include "dynamic_glass.h"
#include <poll.h>

#include <cstdio>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <csignal>
#include <dirent.h>
#include <string>
#include <map>
#include <vector>

#include <sys/stat.h>
#include <sys/wait.h>
#include <ctime>
#include <unistd.h>
#include <limits.h>
#include <algorithm>
#include <fstream>
#include <pwd.h>
#include <sstream>

namespace {

// ---- cores oferecidas ao utilizador no seletor (valores de configuração, não
// cores da interface): a família da marca, do preto-ameixa ao rosa-pálido.
const char* kPalette[] = {
    "#100C10", "#141014", "#24171D", "#39232E", "#3A2833", "#4A3340",
    "#5E4E57", "#A99AA1", "#B5A1AC", "#EADFE5", "#F8F4F6", "#FFFFFF",
    "#4A1F25", "#722f37", "#8F294C", "#9B284D", "#C64A70", "#E6BDCC",
    "#d16a86", "#e88ea6", "#eea0ad", "#E4737C", "#A51D35", "#8b0000",
    "#E0A96A", "#805500", "#251B20", "#F5F0F2", "#000000", "#e0798a",
};
constexpr int nPalette = sizeof kPalette / sizeof kPalette[0];

// ---- modelo de config ----
struct KV { std::string sec, key, val; };
std::vector<KV> conf;

std::string getLocalBin() {
    const char* loc = getenv("NIGOR_LOCAL");
    return (loc && *loc) ? std::string(loc) + "/bin" : std::string("/nigor/bin");
}
std::string sysConfPath() {
    const char* loc = getenv("NIGOR_LOCAL");
    return (loc && *loc) ? std::string(loc) + "/etc/nigor/settings.conf"
                         : std::string("/nigor/etc/nigor/settings.conf");
}
std::string userConfPath() {
    const char* env = getenv("NIGOR_USER_CONF");
    if (env && *env) return env;
    const char* test = getenv("NIGOR_SETTINGS_TEST");
    if (test && *test) return test;
    std::string home = getenv("HOME") ? getenv("HOME") : "";
    (void)home;
    return nigor_appearance::userPath();
}

void parseInto(const std::string& path) {
    FILE* f = fopen(path.c_str(), "r");
    if (!f) return;
    char line[256], sec[64] = "";
    while (fgets(line, sizeof line, f)) {
        char* p = line;
        while (*p == ' ' || *p == '\t') p++;
        size_t n = strlen(p);
        while (n && (p[n-1] == '\n' || p[n-1] == '\r')) p[--n] = 0;
        if (!*p || *p == '#') continue;
        if (*p == '[') {
            char* e = strchr(p, ']');
            if (e) { *e = 0; snprintf(sec, sizeof sec, "%s", p + 1); }
            continue;
        }
        char* eq = strchr(p, '=');
        if (!eq) continue;
        *eq = 0;
        KV kv;
        kv.sec = sec;
        kv.key = p;
        kv.val = eq + 1;
        for (auto& c : conf)
            if (c.sec == kv.sec && c.key == kv.key) { c.val = kv.val; goto next; }
        conf.push_back(kv);
      next:;
    }
    fclose(f);
}

std::string& ref(const std::string& sec, const std::string& key) {
    for (auto& c : conf)
        if (c.sec == sec && c.key == key) return c.val;
    conf.push_back({sec, key, ""});
    return conf.back().val;
}

std::string get(const std::string& sec, const std::string& key,
                const std::string& def = "") {
    for (auto& c : conf)
        if (c.sec == sec && c.key == key) return c.val;
    if (sec == "dock") {
        if (key == "position") return get("taskbar", key, "bottom");
        if (key == "align") return "center";
        if (key == "icon_size") return "40";
        if (key == "active_click") return "minimize";
        if (key == "style") return "capsule";
        if (key == "spacing") return "normal";
        if (key == "glass_intensity") return "normal";
        if (key == "magnify_scale") return "1.16";
        if (key == "traditional_magnify_scale") return "1.07";
        if (key == "magnify_ms") return "200";
        if (key == "max_width") return "90";
        if (key == "padding" || key == "radius") return "0";
        if (key == "opacity") return "66";
        if (key == "blur") return "5";
        if (key == "traditional_opacity") return "96";
        if (key == "traditional_blur") return "2";
        if (key == "background") return nigor_appearance::tokens(get("appearance", "theme") == "light").bg;
        if (key == "glass" || key == "shadow" || key == "traditional_magnify" ||
            key == "magnify" || key == "magnify_neighbours" || key == "tooltip" || key == "previews")
            return "true";
    }
    if (sec == "materials") return "auto";
    if (sec == "particles") {
        if (key == "enabled") return "true";
        if (key == "profile") return "normal";
        if (key == "color") return "glow";
        return "100";
    }
    if (sec == "appearance" && key == "motion") return "normal";
    return def;
}

bool makeDirectories(const std::string& path) {
    if (path.empty()) { errno = EINVAL; return false; }
    std::string current = path[0] == '/' ? "/" : "";
    size_t pos = path[0] == '/' ? 1 : 0;
    while (pos < path.size()) {
        size_t end = path.find('/', pos);
        if (end == std::string::npos) end = path.size();
        if (end > pos) {
            if (!current.empty() && current.back() != '/') current += '/';
            current.append(path, pos, end - pos);
            if (mkdir(current.c_str(), 0755) != 0 && errno != EEXIST)
                return false;
            struct stat st{};
            if (stat(current.c_str(), &st) != 0 || !S_ISDIR(st.st_mode))
                return false;
        }
        pos = end + 1;
    }
    return true;
}

bool saveUser() {
    const std::string path = userConfPath();
    const size_t slash = path.rfind('/');
    if (path.empty() || slash == std::string::npos || slash + 1 == path.size()) {
        errno = EINVAL;
        perror("nigor-settings: caminho de configuracao");
        return false;
    }
    const std::string dir = slash == 0 ? "/" : path.substr(0, slash);
    if (!makeDirectories(dir)) { perror("nigor-settings: mkdir"); return false; }

    std::string tmp = path + ".tmpXXXXXX";
    std::vector<char> temp(tmp.begin(), tmp.end());
    temp.push_back('\0');
    int fd = mkstemp(temp.data());
    if (fd < 0) { perror("nigor-settings: mkstemp"); return false; }
    FILE* f = fdopen(fd, "w");
    if (!f) {
        int saved = errno;
        close(fd);
        unlink(temp.data());
        errno = saved;
        perror("nigor-settings: fdopen");
        return false;
    }
    bool ok = fprintf(f, "# NigorOS - configuracao do utilizador (override)\n"
                         "# Gerado por nigor-settings.\n") >= 0;
    std::string curSec;
    for (auto& c : conf) {
        if (c.sec == "mime") continue;   // «abrir com» vive no xdg-mime, não aqui
        if (c.sec != curSec) {
            curSec = c.sec;
            ok = ok && fprintf(f, "\n[%s]\n", c.sec.c_str()) >= 0;
        }
        ok = ok && fprintf(f, "%s=%s\n", c.key.c_str(), c.val.c_str()) >= 0;
    }
    if (fflush(f) != 0) ok = false;
    if (ok && fsync(fd) != 0) ok = false;
    if (fclose(f) != 0) ok = false;
    if (ok && rename(temp.data(), path.c_str()) == 0) return true;
    int saved = errno ? errno : EIO;
    unlink(temp.data());
    errno = saved;
    perror("nigor-settings: falha ao salvar configuracao");
    return false;
}

// ---- leitura do sistema (comandos fixos, sem dados de fora) ----
std::string runOut(const char* cmd) {
    std::string out;
    if (FILE* f = popen(cmd, "r")) {
        char b[512];
        while (fgets(b, sizeof b, f)) out += b;
        pclose(f);
    }
    while (!out.empty() && (out.back() == '\n' || out.back() == ' ')) out.pop_back();
    return out;
}
// «Abrir com»: programas que declaram um tipo (mimeinfo.cache do sistema e do utilizador).
std::vector<std::string> handlersFor(const std::string& mime) {
    std::vector<std::string> out;
    const char* home = getenv("HOME");
    for (const std::string& path : {std::string("/usr/share/applications/mimeinfo.cache"),
                                     std::string(home ? home : "") + "/.local/share/applications/mimeinfo.cache"}) {
        std::ifstream f(path);
        std::string line;
        while (std::getline(f, line)) {
            if (line.compare(0, mime.size() + 1, mime + "=")) continue;
            std::stringstream ss(line.substr(mime.size() + 1));
            std::string d;
            while (std::getline(ss, d, ';'))
                if (!d.empty() && std::find(out.begin(), out.end(), d) == out.end()) out.push_back(d);
        }
    }
    return out;
}

// ---- páginas/linhas ----
enum Ctrl { TOGGLE, STEPPER, CHOICE, COLOR, ACTION, INFO };
struct Row {
    std::string label, hint, sec, key, unit;
    std::vector<std::string> options;
    int lo = 0, hi = 0, step = 1;
    Ctrl type;
};
struct Page { std::string name, sub; std::vector<Row> rows; };
std::vector<Page> pages;

void buildPages() {
    pages.clear();
    {
        Page p{"Personalização", "Tema, cores e letra", {}};
        p.rows.push_back({"Claro ou escuro", "tema", "appearance", "theme",
                          "", {"dark", "light", "contraste"}, 0, 0, 1, CHOICE});
        p.rows.push_back({"Cor de destaque", "", "appearance", "accent_color",
                          "", {}, 0, 0, 1, COLOR});
        p.rows.push_back({"Tamanho da letra", "em píxeis", "appearance",
                          "font_size", "", {}, 10, 20, 2, STEPPER});
        p.rows.push_back({"Material", "vidro da barra e dos painéis", "appearance", "material",
                          "", {"liquid", "liquid_clear", "liquid_thick", "frosted", "clear", "adaptive", "solid"}, 0, 0, 1, CHOICE});
        p.rows.push_back({"Perfil gráfico", "desempenho: sem vidro nem animações", "appearance", "graphics",
                          "", {"premium", "equilibrado", "desempenho"}, 0, 0, 1, CHOICE});
        p.rows.push_back({"Partículas Red Ember", "Pontos de luz no ambiente de trabalho e no bloqueio", "particles",
                          "enabled", "", {}, 0, 0, 1, TOGGLE});
        p.rows.push_back({"Intensidade das partículas", "", "particles", "profile", "",
                          {"subtle", "normal", "strong"}, 0, 0, 1, CHOICE});
        for (const auto& [label, key] : {std::pair{"Densidade", "density"}, std::pair{"Velocidade", "speed"},
                                        std::pair{"Tamanho", "size"}, std::pair{"Brilho", "glow"}})
            p.rows.push_back({std::string(label) + " das partículas", "", "particles", key,
                              "%", {}, 25, 175, 10, STEPPER});
        p.rows.push_back({"Cor das partículas", "", "particles", "color", "",
                          {"glow", "crimson", "red"}, 0, 0, 1, CHOICE});
        for (const auto& [label, key] : {std::pair{"Menu Iniciar", "menu"}, std::pair{"Ficheiros", "files"},
                                        std::pair{"Definições", "settings"}, std::pair{"Centro de Aplicações", "appcenter"},
                                        std::pair{"Som", "mixer"}, std::pair{"Rede", "network"},
                                        std::pair{"Alternador de janelas", "switcher"}, std::pair{"Notificações", "notifications"},
                                        std::pair{"Centro de controlo", "notification-center"}, std::pair{"Bandeja", "tray"},
                                        std::pair{"Área de transferência", "clipboard"}})
            p.rows.push_back({std::string("Vidro · ") + label, "", "materials", key, "",
                              {"auto", "clear", "regular", "thick"}, 0, 0, 1, CHOICE});
        p.rows.push_back({"Barra de tarefas", "Estilo, animação e vidro", "page", "Barra de tarefas",
                          "", {}, 0, 0, 1, ACTION});
        pages.push_back(p);
    }
    // ---- Som, Rede, Bluetooth, Contas, Aplicações, Atualizações, Abrir com ----
    // INFO: texto lido agora («_info»); ACTION «run»: botão (key) que corre um comando fixo (unit).
    auto info = [](Page& p, const std::string& label, const std::string& value) {
        p.rows.push_back({label, value.empty() ? "—" : value, "_info", label, "", {}, 0, 0, 1, INFO});
    };
    auto action = [](Page& p, const std::string& label, const std::string& hint, const std::string& button, const std::string& cmd) {
        p.rows.push_back({label, hint, "run", button, cmd, {}, 0, 0, 1, ACTION});
    };
    {
        Page p{"Acessibilidade", "Letra, contraste e teclado no ecrã", {}};
        p.rows.push_back({"Tamanho da letra", "em píxeis · até 20", "appearance", "font_size", "", {}, 10, 20, 2, STEPPER});
        p.rows.push_back({"Tema", "«contraste»: preto e branco, máximo contraste", "appearance", "theme",
                          "", {"dark", "light", "contraste"}, 0, 0, 1, CHOICE});
        action(p, "Teclado no ecrã", "Ctrl+Super+O · escrever com o rato", "Abrir", "/nigor/bin/nigor-teclado");
        pages.push_back(p);
    }
    {
        Page p{"Som", "Saída, entrada e volume", {}};
        info(p, "Saída", runOut("pactl list sinks 2>/dev/null | sed -n 's/^\\s*Description: //p' | head -1"));
        info(p, "Volume", runOut("pactl get-sink-volume @DEFAULT_SINK@ 2>/dev/null | grep -o '[0-9]*%' | head -1"));
        info(p, "Microfone", runOut("pactl list sources 2>/dev/null | sed -n 's/^\\s*Description: //p' | grep -v -i monitor | head -1"));
        action(p, "Misturador", "volume por aplicação e escolha da saída", "Abrir", "/nigor/bin/nigor-mixer");
        pages.push_back(p);
    }
    {
        Page p{"Rede e Wi-Fi", "Ligações e redes sem fios", {}};
        info(p, "Ligado a", runOut("nmcli -t -f NAME connection show --active 2>/dev/null | grep -v '^lo$' | head -1"));
        info(p, "Wi-Fi", runOut("nmcli radio wifi 2>/dev/null") == "enabled" ? "ligado" : "desligado");
        action(p, "Redes disponíveis", "escolher rede e palavra-passe", "Abrir", "/nigor/bin/nigor-network");
        pages.push_back(p);
    }
    {
        Page p{"Bluetooth", "Auscultadores, comandos e outros", {}};
        const std::string on = runOut("bluetoothctl show 2>/dev/null | grep -o 'Powered: yes'");
        info(p, "Estado", on.empty() ? "desligado ou sem adaptador" : "ligado");
        action(p, "Dispositivos", "emparelhar e ligar", "Abrir", "blueman-manager");
        pages.push_back(p);
    }
    {
        Page p{"Contas", "O seu utilizador", {}};
        const passwd* pw = getpwuid(getuid());
        std::string name = pw && pw->pw_gecos && *pw->pw_gecos ? pw->pw_gecos : "";
        name = name.substr(0, name.find(','));
        info(p, "Nome", name);
        info(p, "Utilizador", pw ? pw->pw_name : "");
        info(p, "Administrador", runOut("id -nG").find("wheel") != std::string::npos ? "sim (pode usar o sudo)" : "não");
        action(p, "Palavra-passe", "muda a palavra-passe desta conta", "Mudar", "xterm -T 'Mudar palavra-passe' -e passwd");
        action(p, "Nome a mostrar", "o nome no menu Iniciar", "Mudar", "xterm -T 'Mudar nome' -e chfn -f");
        pages.push_back(p);
    }
    {
        Page p{"Aplicações", "Instalar, remover e abrir com", {}};
        info(p, "Instaladas por si", runOut("pacman -Qqe 2>/dev/null | wc -l") + " pacotes · " +
                                     runOut("flatpak list --app 2>/dev/null | wc -l") + " flatpak");
        action(p, "Gerir aplicações", "procurar, instalar e remover", "Abrir", "/nigor/bin/nigor-appcenter");
        // Programas Windows: cada .exe num prefixo Wine próprio (bin/nigor-exe).
        if (access("/usr/bin/wine", X_OK) == 0) {
            const std::string w = runOut("ls -d \"${XDG_DATA_HOME:-$HOME/.local/share}\"/nigor/wine/*/ 2>/dev/null | wc -l");
            info(p, "Aplicações Windows", (w.empty() || w == "0" ? std::string("nenhuma") : w) + " · abrir um .exe instala-o num ambiente só dele");
            action(p, "Remover aplicação Windows", "o ambiente vai para o Lixo (recuperável)", "Gerir",
                   "xterm -T 'Aplicações Windows' -e sh -c '/nigor/bin/nigor-exe --listar; printf \"\\nNome a remover (vazio = nada): \"; "
                   "read n; [ -n \"$n\" ] && /nigor/bin/nigor-exe --remover \"$n\"; sleep 3'");
        }
        static const std::pair<const char*, const char*> kinds[] = {
            {"Navegador", "x-scheme-handler/https"}, {"Pastas", "inode/directory"}, {"Imagens", "image/png"},
            {"PDF", "application/pdf"}, {"Texto", "text/plain"}, {"Vídeo", "video/mp4"}, {"Música", "audio/mpeg"}};
        for (const auto& [label, mime] : kinds) {
            auto opts = handlersFor(mime);
            if (opts.empty()) continue;
            const std::string cur = runOut((std::string("xdg-mime query default ") + mime + " 2>/dev/null").c_str());
            if (!cur.empty() && std::find(opts.begin(), opts.end(), cur) == opts.end()) opts.insert(opts.begin(), cur);
            conf.push_back({"mime", mime, cur.empty() ? opts[0] : cur});
            p.rows.push_back({std::string("Abrir ") + label, "programa por omissão", "mime", mime, "", opts, 0, 0, 1, CHOICE});
        }
        pages.push_back(p);
    }
    {
        // Index: o que a pesquisa do menu lê (bin/nigor-index) e o que fica de fora.
        Page p{"Pesquisa e privacidade", "Index e pastas excluídas", {}};
        info(p, "Ficheiros no índice", runOut("n=$(wc -l < \"${XDG_CACHE_HOME:-$HOME/.cache}/nigor/index.txt\" 2>/dev/null) && echo \"$n · atualizado $(date -r \"${XDG_CACHE_HOME:-$HOME/.cache}/nigor/index.txt\" '+%d/%m %H:%M')\""));
        const std::string ex = runOut("for f in /nigor/etc/nigor/settings.conf \"${XDG_CONFIG_HOME:-$HOME/.config}/nigor/settings.conf\"; do [ -r \"$f\" ] && sed -n '/^\\[index\\]/,/^\\[/{s/^exclude[[:space:]]*=[[:space:]]*//p}' \"$f\"; done | tail -1");
        info(p, "Pastas excluídas", ex.empty() ? "nenhuma (ocultas e node_modules ficam sempre de fora)" : ex);
        action(p, "Reconstruir o índice", "lê de novo a pasta pessoal, com prioridade mínima", "Reconstruir", "/nigor/bin/nigor-index");
        action(p, "Editar pastas excluídas", "uma linha exclude= com caminhos separados por vírgulas", "Editar",
               "f=\"${XDG_CONFIG_HOME:-$HOME/.config}/nigor/settings.conf\"; mkdir -p \"$(dirname \"$f\")\"; "
               "grep -q '^\\[index\\]' \"$f\" 2>/dev/null || printf '\\n[index]\\nexclude=~/yay, ~/go\\n' >> \"$f\"; "
               "xterm -T 'Pastas excluídas da pesquisa' -e nano \"$f\"");
        pages.push_back(p);
    }
    {
        Page p{"Atualizações", "Sistema e aplicações", {}};
        const std::string n = runOut("checkupdates 2>/dev/null | wc -l");
        info(p, "Disponíveis", n == "0" ? "o sistema está atualizado" : n + " pacotes");
        info(p, "Última atualização", runOut("grep 'starting full system upgrade' /var/log/pacman.log 2>/dev/null | tail -1 | cut -c2-17 | tr T ' '"));
        action(p, "Atualizar agora", "pede a palavra-passe de administrador", "Atualizar", "xterm -T 'Atualizar o NigorOS' -e /nigor/bin/nigor-apps-atualizar");
        pages.push_back(p);
    }
    {
        Page p{"Área de trabalho", "Ícones, grelha e imagem de fundo", {}};
        p.rows.push_back({"Mostrar ícones", "", "desktop", "show_icons", "",
                          {}, 0, 0, 1, TOGGLE});
        p.rows.push_back({"Mostrar grelha", "", "desktop", "show_grid", "",
                          {}, 0, 0, 1, TOGGLE});
        p.rows.push_back({"Widgets", "relógio, CPU, memória, disco e bateria", "desktop", "widgets", "",
                          {}, 0, 0, 1, TOGGLE});
        p.rows.push_back({"Tamanho dos ícones", "em píxeis", "desktop", "icon_size", "", {}, 32,
                          96, 8, STEPPER});
        p.rows.push_back({"Cor das etiquetas", "", "desktop", "label_color",
                          "", {}, 0, 0, 1, COLOR});
        p.rows.push_back({"Imagem de fundo", "", "wallpaper", "path", "",
                          {}, 0, 0, 1, ACTION});
        p.rows.push_back({"Ajuste da imagem", "como a imagem preenche o ecrã",
                          "wallpaper", "mode", "",
                          {"fill", "center", "tile", "max", "scale"}, 0, 0,
                          1, CHOICE});
        p.rows.push_back({"Cor de fundo sem imagem", "", "wallpaper", "fallback_color",
                          "", {}, 0, 0, 1, COLOR});
        pages.push_back(p);
    }
    {
        Page p{"Barra de tarefas", "As alterações aparecem imediatamente na barra", {}};
        const bool traditional = get("dock", "style") == "traditional";
        p.rows.push_back({"Estilo da barra de tarefas", "", "dock", "style",
                          "", {"capsule", "traditional"}, 0, 0, 1, CHOICE});
        p.rows.push_back({"Posição", "Borda do ecrã", "dock", "position",
                          "", {"bottom", "top", "left", "right"}, 0, 0, 1, CHOICE});
        p.rows.push_back({"Alinhamento das aplicações", "", "dock", "align",
                          "", {"center", "start", "end"}, 0, 0, 1, CHOICE});
        p.rows.push_back({"Espaçamento dos ícones", "", "dock", "spacing",
                          "", {"compact", "normal", "wide"}, 0, 0, 1, CHOICE});
        if (traditional) {
            p.rows.push_back({"Altura da barra", "", "taskbar", "height",
                              "px", {}, 22, 80, 2, STEPPER});
        } else {
            p.rows.push_back({"Largura máxima da cápsula", "", "dock", "max_width",
                              "%", {}, 50, 100, 5, STEPPER});
            p.rows.push_back({"Raio da cápsula", "0 mantém o raio automático", "dock", "radius",
                              "px", {}, 0, 48, 2, STEPPER});
            p.rows.push_back({"Margem interna", "", "dock", "padding",
                              "px", {}, 0, 18, 2, STEPPER});
        }
        p.rows.push_back({"Tamanho dos ícones", "", "dock", "icon_size",
                          "px", {}, 28, 64, 2, STEPPER});
        p.rows.push_back({"Ampliar ícones", "", "dock", traditional ? "traditional_magnify" : "magnify",
                          "", {}, 0, 0, 1, TOGGLE});
        p.rows.push_back({"Ampliar ícones vizinhos", "", "dock", "magnify_neighbours",
                          "", {}, 0, 0, 1, TOGGLE});
        p.rows.push_back({"Ampliação máxima", "", "dock", traditional ? "traditional_magnify_scale" : "magnify_scale",
                          "", traditional ? std::vector<std::string>{"1.04", "1.07", "1.10"}
                                          : std::vector<std::string>{"1.10", "1.16", "1.22", "1.28"}, 0, 0, 1, CHOICE});
        p.rows.push_back({"Duração da ampliação", "", "dock", "magnify_ms",
                          "ms", {}, 100, 400, 20, STEPPER});
        p.rows.push_back({"Movimento do sistema", "Também se aplica ao menu e aos painéis", "appearance", "motion",
                          "", {"normal", "reduced", "off"}, 0, 0, 1, CHOICE});
        p.rows.push_back({"Liquid Glass", "Segue a preferência global de material", "dock", "glass",
                          "", {}, 0, 0, 1, TOGGLE});
        p.rows.push_back({"Intensidade do vidro", "", "dock", "glass_intensity",
                          "", {"subtle", "normal", "strong"}, 0, 0, 1, CHOICE});
        p.rows.push_back({"Opacidade", "O contraste do texto pode elevar o mínimo", "dock",
                          traditional ? "traditional_opacity" : "opacity", "%", {}, 45, 100, 2, STEPPER});
        p.rows.push_back({"Desfoque", "", "dock", traditional ? "traditional_blur" : "blur",
                          "px", {}, 0, 12, 1, STEPPER});
        p.rows.push_back({"Sombra", "", "dock", "shadow", "", {}, 0, 0, 1, TOGGLE});
        p.rows.push_back({"Cor de fundo", "", "dock", "background", "", {}, 0, 0, 1, COLOR});
        p.rows.push_back({"Mostrar nome da aplicação", "", "dock", "tooltip",
                          "", {}, 0, 0, 1, TOGGLE});
        p.rows.push_back({"Pré-visualizar janelas", "", "dock", "previews",
                          "", {}, 0, 0, 1, TOGGLE});
        p.rows.push_back({"Clique na aplicação ativa", "", "dock", "active_click",
                          "", {"minimize", "none", "cycle"}, 0, 0, 1, CHOICE});
        p.rows.push_back({"Mostrar relógio", "hora no canto da barra",
                          "taskbar", "show_clock", "", {}, 0, 0, 1, TOGGLE});
        p.rows.push_back({"Mostrar segundos", "", "taskbar", "show_seconds",
                          "", {}, 0, 0, 1, TOGGLE});
        p.rows.push_back({"Percentagem atual do processador", "", "taskbar",
                          "show_cpu", "", {}, 0, 0, 1, TOGGLE});
        p.rows.push_back({"Memória usada", "", "taskbar", "show_ram",
                          "", {}, 0, 0, 1, TOGGLE});
        p.rows.push_back({"Mostrar nome do dispositivo", "", "taskbar",
                          "show_hostname", "", {}, 0, 0, 1, TOGGLE});
        p.rows.push_back({"Ocultar automaticamente", "", "taskbar",
                          "auto_hide", "", {}, 0, 0, 1, TOGGLE});
        pages.push_back(p);
    }
    {
        Page p{"Janelas", "Molduras e barra de título", {}};
        p.rows.push_back({"Altura da barra de título", "18 a 36 píxeis",
                          "window_manager", "titlebar_height", "", {}, 18, 36,
                          2, STEPPER});
        p.rows.push_back({"Espessura da moldura", "em píxeis", "window_manager",
                          "border_width", "", {}, 0, 6, 1, STEPPER});
        p.rows.push_back({"Cor da moldura ativa", "", "window_manager",
                          "active_border_color", "", {}, 0, 0, 1, COLOR});
        p.rows.push_back({"Cor da moldura inativa", "", "window_manager",
                          "inactive_border_color", "", {}, 0, 0, 1, COLOR});
        p.rows.push_back({"Janelas gelatina (wobbly)", "ondulam ao arrastar",
                          "window_manager", "wobbly", "", {}, 0, 0, 1, TOGGLE});
        p.rows.push_back({"Intensidade do wobbly", "1 rígido a 10 muito mole",
                          "window_manager", "wobbly_intensity", "", {}, 1, 10, 1, STEPPER});
        p.rows.push_back({"Disposição do Alt+Tab", "", "window_manager", "switcher_layout",
                          "", {"horizontal", "vertical"}, 0, 0, 1, CHOICE});
        pages.push_back(p);
    }
    {
        Page p{"Sistema", "Informação da sessão", {}};
        char host[128] = "?";
        gethostname(host, sizeof host);
        p.rows.push_back({"Nome do dispositivo", host, "", "", "", {}, 0, 0,
                          1, INFO});
        p.rows.push_back({"Página inicial", "do navegador", "desktop",
                          "homepage", "", {}, 0, 0, 1, INFO});
        p.rows.push_back({"Segundo ecrã", "Super+P também muda", "display", "mode", "",
                          {"computador", "duplicar", "estender", "segundo"}, 0, 0, 1, CHOICE});
        p.rows.push_back({"Posição do segundo ecrã", "no modo estender; Super+P → Organizar ecrãs", "display",
                          "position", "", {"direita", "esquerda", "cima", "baixo"}, 0, 0, 1, CHOICE});
        pages.push_back(p);
    }
    if (access("/usr/bin/cybersafe-nigor-status", X_OK) == 0) {
        // Atalho para o Centro de Segurança (CyberSafe, opcional). Não guarda nada: só abre a janela.
        Page p{"Segurança", "CyberSafe e Centro de Segurança", {}};
        p.rows.push_back({"Centro de Segurança", "estado, Scanner, histórico e atualizações",
                          "security", "center", "", {}, 0, 0, 1, ACTION});
        pages.push_back(p);
    }
}

// Botões «run»: comandos fixos escritos neste ficheiro (nunca vindos de fora); duplo fork.
void runDetached(const std::string& cmd) {
    const pid_t pid = fork();
    if (pid == 0) {
        setsid();
        if (fork() == 0) { execl("/bin/sh", "sh", "-c", cmd.c_str(), (char*)nullptr); _exit(127); }
        _exit(0);
    }
    if (pid > 0) waitpid(pid, nullptr, 0);
}

// O Centro de Segurança fica independente das Definições: duplo fork, sem shell.
void openSecurityCenter() {
    const pid_t pid = fork();
    if (pid == 0) {
        setsid();
        if (fork() == 0) {
            execl("/nigor/bin/nigor-security-center", "nigor-security-center", (char*)nullptr);
            _exit(127);
        }
        _exit(0);
    }
    if (pid > 0) waitpid(pid, nullptr, 0);
}

// ---- X11 ----
Display* dpy = nullptr;
Window win = 0;
GC gc = 0;
int scr = 0;
// Tokens (appearance.h). cAccent é a cor de destaque escolhida pelo utilizador
// (corpo da fita e toggle ligado); cRibbonHi é o fio de luz da fita.
unsigned long cBg, cSurface, cStrong, cBorder, cText, cMuted, cAccent;
unsigned long cRibbonHi, cError, cKnob;
nigor_text::Font font, titleFont;
int W = 820;
int H = 640, scrollRows = 0;
constexpr int NAVW = 190, ROWH = 40;
int curPage = 0;
int colorPopupRow = -1;
long toastUntil = 0;
long toastErrorUntil = 0;

std::vector<std::pair<int, int>> rowHits;  // (page,row) por retângulo clicável

unsigned long hexColor(const char* hex, unsigned long fb) {
    XColor p{};
    Colormap cm = DefaultColormap(dpy, scr);
    if (XParseColor(dpy, cm, hex, &p) && XAllocColor(dpy, cm, &p))
        return p.pixel;
    return fb;
}

void drawStr(Pixmap buf, int x, int y, const std::string& s, unsigned long col,
             const nigor_text::Font& f = font) {
    XSetForeground(dpy, gc, col);
    nigor_text::draw(dpy, buf, gc, f, x, y, s);
}

std::string valueLabel(const Row& r) {
    std::string v = get(r.sec, r.key);
    if (r.type == TOGGLE) return v == "true" ? "ON" : "OFF";
    if (r.type == STEPPER) return v + " " + r.unit;
    if (r.sec == "materials" || (r.sec == "appearance" && r.key == "material")) {
        static const std::map<std::string, std::string> labels{
            {"auto", "Global"}, {"regular", "Regular"}, {"clear", "Clear"}, {"thick", "Thick"},
            {"liquid", "Liquid Regular"}, {"liquid_clear", "Liquid Clear"}, {"liquid_thick", "Liquid Thick"},
            {"frosted", "Vidro escuro"}, {"adaptive", "Adaptativo"}, {"solid", "Sólido"}};
        if (const auto it = labels.find(v); it != labels.end()) return it->second;
    }
    if (r.sec == "particles" && r.key == "profile" && v == "normal") return "Equilibrado";
    if (r.sec == "dock" || r.sec == "particles" || (r.sec == "appearance" && r.key == "motion")) {
        static const std::map<std::string, std::string> labels{
            {"bottom", "Inferior"}, {"top", "Superior"}, {"left", "Esquerda"}, {"right", "Direita"},
            {"center", "Centro"}, {"start", "Início"}, {"end", "Fim"}, {"minimize", "Minimizar"},
            {"none", "Sem ação"}, {"cycle", "Alternar janelas"},
            {"normal", "Normal"}, {"reduced", "Reduzido"}, {"off", "Desligado"},
            {"capsule", "Dock em cápsula"}, {"traditional", "Barra tradicional"},
            {"glow", "Red Glow"}, {"crimson", "Carmesim"}, {"red", "Nigor Red"}, {"compact", "Compacto"}, {"wide", "Espaçado"}, {"subtle", "Discreta"}, {"strong", "Intensa"}};
        if (const auto it = labels.find(v); it != labels.end()) return it->second;
        if (r.key == "magnify_scale" || r.key == "traditional_magnify_scale") {
            std::replace(v.begin(), v.end(), '.', ',');
            return v + "×";
        }
    }
    if (r.sec == "mime" && v.size() > 8 && v.compare(v.size() - 8, 8, ".desktop") == 0) return v.substr(0, v.size() - 8);
    return v;
}

void applySettingsAppearance();
bool saveAndApply(const std::string& sec, const std::string& key,
                  const std::string& oldValue);
bool toastApplyError = false;

nigor_liquid::LiveWindowGlass gGlass{"settings"};   // o vidro do menu Iniciar sobre o papel de parede
void drawAll() {
    Pixmap buf = XCreatePixmap(dpy, win, W, H, DefaultDepth(dpy, scr));
    if (!gGlass.paint(dpy, buf, gc, W, H)) {
        XSetForeground(dpy, gc, cBg);
        XFillRectangle(dpy, buf, gc, 0, 0, W, H);
        // nav
        XSetForeground(dpy, gc, cSurface);
        XFillRectangle(dpy, buf, gc, 0, 0, NAVW, H);
    }
    XSetForeground(dpy,gc,cBorder);
    XDrawLine(dpy,buf,gc,NAVW-1,0,NAVW-1,H);
    int ny = 40;
    const int navIcons[] = {1,2,4,6,5,8};
    for (size_t i = 0; i < pages.size(); i++) {
        if ((int)i == curPage) {
            XSetForeground(dpy, gc, cStrong);
            XFillRectangle(dpy, buf, gc, 0, ny - 18, NAVW, ROWH);
            XSetForeground(dpy, gc, cAccent);
            XFillRectangle(dpy, buf, gc, 0, ny - 18, 3, ROWH);
            XSetForeground(dpy, gc, cRibbonHi);
            XDrawLine(dpy, buf, gc, 2, ny - 18, 2, ny - 18 + ROWH - 1);
        }
        ember::icon(dpy,buf,gc,navIcons[i],14,ny-12,
                    (int)i == curPage ? cRibbonHi : cMuted);
        drawStr(buf, 40, ny, pages[i].name,
                (int)i == curPage ? cText : cMuted);
        ny += ROWH;
    }
    // header página
    Page& pg = pages[curPage];
    drawStr(buf, NAVW + 24, 34, pg.name, cText, titleFont);
    drawStr(buf, NAVW + 24, 54, pg.sub, cMuted);
    if(W>=760) {
        const std::string motto = "O teu espaço, à tua maneira";
        drawStr(buf,W-24-nigor_text::width(dpy,font,motto),39,motto,cMuted);
    }
    XSetForeground(dpy,gc,cAccent);
    XFillRectangle(dpy,buf,gc,NAVW+24,65,32,3);
    XSetForeground(dpy,gc,cRibbonHi);
    XDrawLine(dpy,buf,gc,NAVW+24,65,NAVW+24+31,65);
    rowHits.clear();
    int y = 84 - scrollRows * (ROWH + 8);
    for (size_t ri = 0; ri < pg.rows.size(); ri++) {
        Row& r = pg.rows[ri];
        if(y < 76 || y+42 > H-48) { y += ROWH+8;continue; }
        XSetForeground(dpy,gc,cBorder);
        XDrawLine(dpy,buf,gc,NAVW+24,y+44,W-24,y+44);
        drawStr(buf, NAVW + 24, y + 17, r.label, cText);
        if (!r.hint.empty()) drawStr(buf, NAVW + 24, y + 33, nigor_text::fit(dpy, font, r.hint, W - NAVW - 48), cMuted);
        std::string val = valueLabel(r);
        int cx = W - 200;
        switch (r.type) {
            case TOGGLE: {
                bool on = get(r.sec, r.key) == "true";
                ember::rounded(dpy,buf,gc,cx,y+8,44,22,11,on?cAccent:cBorder);
                ember::rounded(dpy,buf,gc,on?cx+24:cx+3,y+11,17,16,8,on?cKnob:cMuted);
                drawStr(buf,cx+58,y+24,on?"Ligado":"Desligado",on?cText:cMuted);
                break;
            }
            case STEPPER:
                ember::rounded(dpy,buf,gc,cx,y+6,108,28,nigor_appearance::r1,cBorder);
                ember::rounded(dpy,buf,gc,cx+1,y+7,106,26,nigor_appearance::r1-1,cStrong);
                drawStr(buf, cx + 8, y + 23, "- ", cMuted);
                drawStr(buf, cx + 32, y + 24, val, cText);
                drawStr(buf, cx + 80, y + 24, " +", cText);
                break;
            case CHOICE:
                ember::rounded(dpy,buf,gc,cx,y+6,150,28,nigor_appearance::r1,cBorder);
                ember::rounded(dpy,buf,gc,cx+1,y+7,148,26,nigor_appearance::r1-1,cStrong);
                drawStr(buf, cx + 8, y + 23, val + " >", cText);
                break;
            case COLOR: {
                std::string v = get(r.sec, r.key);
                XSetForeground(dpy, gc, hexColor(v.c_str(), cBorder));
                XFillRectangle(dpy, buf, gc, cx, y + 6, 30, 24);
                XSetForeground(dpy, gc, cBorder);
                XDrawRectangle(dpy, buf, gc, cx, y + 6, 30, 24);
                drawStr(buf, cx + 38, y + 23, v, cMuted);
                break;
            }
            case ACTION:
                ember::rounded(dpy,buf,gc,cx,y+6,150,28,nigor_appearance::r1,cBorder);
                ember::rounded(dpy,buf,gc,cx+1,y+7,148,26,nigor_appearance::r1-1,cStrong);
                drawStr(buf, cx + 12, y + 24, r.key == "center" || r.sec == "page" ? "Abrir" : r.sec == "run" ? r.key : "Escolher imagem", cText);
                break;
            case INFO:
                // Leituras do sistema («_info»): o valor já aparece debaixo do título.
                if (r.sec != "_info") drawStr(buf, cx, y + 23, get(r.sec, r.key, r.hint), cMuted);
                break;
        }
        rowHits.push_back({curPage, (int)ri});
        y += ROWH + 8;
    }
    // popup de cor
    if (colorPopupRow >= 0) {
        int px = W - 320, py = 60, cell = 28;
        int cols = 6;
        int rows = (nPalette + cols - 1) / cols;
        XSetForeground(dpy, gc, cStrong);
        XFillRectangle(dpy, buf, gc, px, py, cols * cell + 8,
                       rows * cell + 8);
        XSetForeground(dpy, gc, cBorder);
        XDrawRectangle(dpy, buf, gc, px, py, cols * cell + 8, rows * cell + 8);
        for (int i = 0; i < nPalette; i++) {
            int bx = px + 4 + (i % cols) * cell, by = py + 4 + (i / cols) * cell;
            XSetForeground(dpy, gc,
                           hexColor(kPalette[i], BlackPixel(dpy, scr)));
            XFillRectangle(dpy, buf, gc, bx, by, cell - 4, cell - 4);
        }
    }
    XSetForeground(dpy,gc,cBorder);
    XDrawLine(dpy,buf,gc,NAVW+24,H-46,W-24,H-46);
    // A single status line avoids painting toasts over the default message.
    // toast
    long now = time(nullptr);
    if (now < toastErrorUntil)
        drawStr(buf, NAVW + 20, H - 20,
                toastApplyError ? "Guardado, mas não foi possível aplicar" :
                                  "Não foi possível guardar; alteração desfeita",
                cError);
    else if (now < toastUntil)
        drawStr(buf, NAVW + 24, H - 20, "Guardado e aplicado", cText);
    else
        drawStr(buf,NAVW+24,H-20,(int)pg.rows.size()*(ROWH+8)>H-132 ?
            "Roda do rato: mais opções" : "As alterações são guardadas automaticamente",cMuted);
    XCopyArea(dpy, buf, win, gc, 0, 0, W, H, 0, 0);
    XFreePixmap(dpy, buf);
    XFlush(dpy);
}

void loadPalette(bool light) {
    const nigor_appearance::Tokens& t = nigor_appearance::tokens(light);
    cBg = hexColor(t.bg, WhitePixel(dpy, scr));
    cSurface = hexColor(t.surface, cBg);
    cStrong = hexColor(t.raised, cBg);
    cBorder = hexColor(t.outline, cBg);
    cText = hexColor(t.text, BlackPixel(dpy, scr));
    cMuted = hexColor(t.textDim, cText);
    cRibbonHi = hexColor(t.accent, cText);
    cError = hexColor(t.error, cText);
    cAccent = hexColor(get("appearance", "accent_color", t.accentFill).c_str(), cRibbonHi);
    // O botão do toggle tem de se ver sobre o destaque nos dois temas.
    cKnob = hexColor(light ? t.surface : t.text, cText);
}

void applySettingsAppearance() {
    bool light = get("appearance", "theme", "dark") == "light";
    loadPalette(light);
    XSetWindowBackground(dpy, win, cBg);
    XSetWindowBorder(dpy, win, cBorder);
}

bool processMatches(pid_t pid, const std::string& executable,
                    const std::string& display) {
    char procPath[64];
    snprintf(procPath, sizeof procPath, "/proc/%ld", (long)pid);
    struct stat st{};
    if (stat(procPath, &st) != 0 || st.st_uid != getuid()) return false;
    char linkPath[96], target[PATH_MAX];
    snprintf(linkPath, sizeof linkPath, "/proc/%ld/exe", (long)pid);
    ssize_t length = readlink(linkPath, target, sizeof target - 1);
    if (length <= 0) return false;
    target[length] = '\0';
    if (executable != target) return false;
    snprintf(linkPath, sizeof linkPath, "/proc/%ld/environ", (long)pid);
    FILE* f = fopen(linkPath, "r");
    if (!f) return false;
    const std::string wanted = "DISPLAY=" + display;
    std::string item;
    bool found = false;
    int ch;
    while ((ch = fgetc(f)) != EOF) {
        if (ch == '\0') {
            if (item == wanted) { found = true; break; }
            item.clear();
        } else {
            item.push_back((char)ch);
        }
    }
    if (!found && item == wanted) found = true;
    fclose(f);
    return found;
}

std::vector<pid_t> findDisplayProcesses(const std::string& executable,
                                        const std::string& display) {
    std::vector<pid_t> result;
    DIR* proc = opendir("/proc");
    if (!proc) return result;
    while (dirent* entry = readdir(proc)) {
        char* end = nullptr;
        long value = strtol(entry->d_name, &end, 10);
        if (!end || *end || value <= 1 || value == (long)getpid()) continue;
        if (processMatches((pid_t)value, executable, display))
            result.push_back((pid_t)value);
    }
    closedir(proc);
    return result;
}

bool signalDisplayProcesses(const std::string& executable,
                           const std::string& display, int sig) {
    bool ok = true;
    for (pid_t pid : findDisplayProcesses(executable, display))
        if (kill(pid, sig) != 0 && errno != ESRCH) ok = false;
    return ok;
}

bool notifyApplied(const std::string& sec, const std::string& key) {
    if(sec=="appearance" && key=="theme") {
        const std::string bridge=getLocalBin()+"/nigor-theme-sync";
        if(access(bridge.c_str(),X_OK)==0) {
            const pid_t child=fork();
            if(child==0){execl(bridge.c_str(),bridge.c_str(),"apply",(char*)nullptr);_exit(127);}
            if(child>0){int status=0;while(waitpid(child,&status,0)<0 && errno==EINTR){}}
        }
    }
    if (dpy) {
        if (sec == "dock" || sec == "taskbar") {
            unsigned long preview = 1;
            XChangeProperty(dpy, RootWindow(dpy, scr), XInternAtom(dpy, "_NIGOR_BAR_PREVIEW", False),
                            XA_CARDINAL, 32, PropModeReplace, reinterpret_cast<unsigned char*>(&preview), 1);
        }
        nigor_appearance::notify(dpy);
    }
    bool ok = true;
    const char* envDisplay = getenv("DISPLAY");
    const std::string display = envDisplay ? envDisplay : "";
    const bool wmChange = sec == "window_manager" || sec == "taskbar" ||
                          (sec == "appearance" && key == "font_size");
    const bool desktopChange = sec == "desktop" || sec == "wallpaper" ||
                               (sec == "appearance" &&
                                (key == "accent_color" || key == "font_size"));
    if (!display.empty() && wmChange)
        ok = signalDisplayProcesses(getLocalBin() + "/nigor-wm", display, SIGHUP) && ok;
    if (!display.empty() && desktopChange)
        ok = signalDisplayProcesses(getLocalBin() + "/nigor-desktop", display, SIGHUP) && ok;
    if (sec == "display") {
        // Aplica já o modo do segundo ecrã (sem ecrã externo, fica só o do computador).
        const std::string tool = getLocalBin() + "/nigor-display";
        const pid_t child = fork();
        if (child == 0) { execl(tool.c_str(), tool.c_str(), "apply", (char*)nullptr); _exit(127); }
        if (child > 0) { int status = 0; while (waitpid(child, &status, 0) < 0 && errno == EINTR) {} }
        else ok = false;
    }
    if (sec == "wallpaper") {
        const std::string wallpaperInit = getLocalBin() + "/nigor-wallpaper-init";
        pid_t child = fork();
        if (child == 0) {
            execl(wallpaperInit.c_str(), wallpaperInit.c_str(), (char*)nullptr);
            _exit(127);
        }
        if (child < 0) {
            ok = false;
        } else {
            int status = 0;
            while (waitpid(child, &status, 0) < 0) {
                if (errno != EINTR) { ok = false; break; }
            }
            if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) ok = false;
        }
    }
    const bool barChange = sec == "taskbar" ||
                           (sec == "appearance" &&
                            (key == "font_size" || key == "accent_color"));
    if (!display.empty() && barChange)
        ok = signalDisplayProcesses(getLocalBin() + "/nigor-bar", display, SIGHUP) && ok;
    return ok;
}

bool saveAndApply(const std::string& sec, const std::string& key,
                  const std::string& oldValue) {
    if (!saveUser()) {
        ref(sec, key) = oldValue;
        toastUntil = 0;
        toastApplyError = false;
        toastErrorUntil = time(nullptr) + 5;
        if (sec == "appearance") applySettingsAppearance();
        return false;
    }
    if (sec == "appearance") applySettingsAppearance();
    if (!notifyApplied(sec, key)) {
        toastUntil = 0;
        toastApplyError = true;
        toastErrorUntil = time(nullptr) + 5;
        return false;
    }
    toastApplyError = false;
    toastErrorUntil = 0;
    toastUntil = time(nullptr) + 2;
    return true;
}

void colorPopupRect(int& x, int& y, int& cols, int& rows) {
    x = W - 320; y = 60; cols = 6; rows = (nPalette + cols - 1) / cols;
}

bool colorPopupHit(int mx, int my, int& paletteIdx) {
    (void)paletteIdx;
    if (colorPopupRow < 0) return false;
    int px, py, cols, rows;
    colorPopupRect(px, py, cols, rows);
    if (mx < px || my < py || mx > px + cols * 28 + 8 ||
        my > py + rows * 28 + 8)
        return true;  // clique fora fecha
    int cx = (mx - px - 4) / 28, cy = (my - py - 4) / 28;
    int i = cy * cols + cx;
    if (i >= 0 && i < nPalette) {
        Row& r = pages[curPage].rows[colorPopupRow];
        std::string oldValue = get(r.sec, r.key);
        ref(r.sec, r.key) = kPalette[i];
        saveAndApply(r.sec, r.key, oldValue);
    }
    colorPopupRow = -1;
    return true;
}

bool chooseWallpaper() {
    const std::string picker = getLocalBin() + "/nigor-picker";
    std::string cmd = "(" + picker + ") > /tmp/nigor-wallpaper-path.txt 2>/dev/null";
    if (system(cmd.c_str()) != 0) return false;
    FILE* f = fopen("/tmp/nigor-wallpaper-path.txt", "r");
    if (!f) return false;
    char path[512];
    bool selected = fgets(path, sizeof path, f) != nullptr;
    fclose(f);
    if (!selected) return false;
    path[strcspn(path, "\r\n")] = 0;
    if (!*path || get("wallpaper", "path") == path) return false;
    ref("wallpaper", "path") = path;
    return true;
}

int rowAt(int mx, int my) {
    if (mx < 0 || mx >= W || my < 0 || my >= H) return -1;
    if (mx < NAVW) return -2;  // nav
    if(my<76 || my>=H-48) return -1;
    int y = 84 - scrollRows * (ROWH + 8);
    for (size_t i = 0; i < pages[curPage].rows.size(); i++, y += ROWH + 8)
        if (my >= y && my < y + ROWH) return (int)i;
    return -1;
}

int navAt(int mx, int my) {
    if (mx < 0 || mx >= NAVW) return -1;
    int ny = 40;
    for (size_t i = 0; i < pages.size(); i++, ny += ROWH)
        if (my >= ny - 18 && my < ny + ROWH - 18) return (int)i;
    return -1;
}
}  // namespace

// ---- selftest headless ----
static int selftest() {
    parseInto(sysConfPath());
    parseInto(userConfPath());
    buildPages();
    std::string before = get("appearance", "accent_color");
    if (before.empty()) { puts("selftest: sem accent_color — FALHOU"); return 1; }
    ref("appearance", "accent_color") = "#123456";
    char tmpl[] = "/tmp/nigor-settings-selftestXXXXXX";
    int fd = mkstemp(tmpl);
    if (fd < 0) { perror("mkstemp"); return 1; }
    close(fd);
    // NIGOR_USER_CONF tem prioridade: substituí-lo garante que o selftest
    // nunca grava preferências reais, mesmo quando há um override no ambiente.
    setenv("NIGOR_USER_CONF", tmpl, 1);
    bool saved = saveUser();
    conf.clear();
    parseInto(tmpl);
    std::string after = get("appearance", "accent_color");
    bool ok = saved && after == "#123456";
    // restaurar valor em memória não precisa: ficheiro temp vai fora
    unlink(tmpl);
    printf("selftest: round-trip %s (accent %s → %s, páginas=%zu, linhas=%zu)\n",
           ok ? "OK" : "FALHOU", before.c_str(), after.c_str(), pages.size(),
           pages[0].rows.size() + pages[1].rows.size() +
               pages[2].rows.size() + pages[3].rows.size() +
               pages[4].rows.size() + pages[5].rows.size());  // + posição do segundo ecrã
    int failures = ok ? 0 : 1;
    auto check = [&](bool passed, const char* label) {
        printf("%s %s\n", passed ? "PASS" : "FAIL", label);
        if (!passed) ++failures;
    };
    for (size_t page = 0; page < pages.size(); ++page) {
        check(navAt(14, 40 + (int)page * ROWH) == (int)page,
              "menu lateral seleciona a aba clicada");
        check(navAt(W - 200, 40 + (int)page * ROWH) == -1,
              "conteudo da pagina nao seleciona abas");
        curPage = (int)page;
        for (size_t row = 0; row < pages[page].rows.size(); ++row) {
            const int visible = std::max(1, (H - 84 - 48) / (ROWH + 8));
            scrollRows = std::max(0, (int)row - visible + 1);
            int y = 84 + ((int)row - scrollRows) * (ROWH + 8) + 16;
            check(navAt(W - 200 + 10, y) == -1 &&
                      rowAt(W - 200 + 10, y) == (int)row,
                  "clique na opcao pertence a linha, nao ao menu");
        }
    }
    check(navAt(-1, 40) == -1 && navAt(NAVW, 40) == -1,
          "limites horizontais do menu");
    setenv("NIGOR_USER_CONF", "/proc/self/status/nigor-settings.conf", 1);
    check(!saveUser(), "falha de escrita e reportada sem sobrescrever configuracao");
    setenv("NIGOR_USER_CONF", tmpl, 1);
    check(rowAt(W, 100) == -1 && rowAt(500, H) == -1,
          "cliques fora da janela nao editam configuracao");
    // Tokens: a ordem de panel() é contrato com os painéis de som e rede, e o
    // texto tem de ter contraste >= 4.5:1 (a fita/acento, que é gráfico, >= 3:1).
    for (bool light : {false, true}) {
        const auto& t = nigor_appearance::tokens(light);
        const auto& p = nigor_appearance::panel(light);
        check(p[0] == t.bg && p[3] == t.accent && p[4] == t.text && p[10] == t.warn,
              "panel() segue os tokens na ordem historica");
        auto pair = [&](const char* name, const char* fg, const char* bg, double floor) {
            const double ratio = nigor_appearance::contrast(fg, bg);
            printf("%s contraste %s %s: %.2f (min %.1f)\n", ratio >= floor ? "PASS" : "FAIL",
                   light ? "claro" : "escuro", name, ratio, floor);
            if (ratio < floor) ++failures;
        };
        for (const char* bg : {t.bg, t.surface, t.raised, t.sunken}) {
            pair("texto", t.text, bg, 4.5);
            pair("texto secundario", t.textDim, bg, 4.5);
        }
        pair("texto sobre ativo", t.text, t.accentFill, 4.5);
        for (const char* bg : {t.bg, t.surface, t.raised}) {
            pair("erro", t.error, bg, 4.5);
            pair("aviso", t.warn, bg, 4.5);
            pair("fita", t.accent, bg, 3.0);
        }
    }
    check(nigor_appearance::contrast("#000000", "#FFFFFF") > 20.9, "contraste preto/branco = 21");
    // Vidro: o alfa de cada material mantém texto e texto secundário >= 4.5:1
    // sobre o fundo que o material promete (qualquer, ou o medido no Adaptive).
    {
        using namespace nigor_glass;
        const std::vector<Rgb> darkPaper{{0.05, 0.04, 0.08}, {0.20, 0.10, 0.15}, {0.30, 0.25, 0.30}};
        const std::vector<Rgb> brightPaper{{0.95, 0.95, 0.97}, {0.80, 0.85, 0.90}};
        for (bool light : {false, true}) {
            const auto& t = nigor_appearance::tokens(light);
            // Texto principal e o secundário que o vidro escolheu (sp.dim).
            auto worst = [&](const Spec& sp, const std::vector<Rgb>& bgs) {
                double w = 99;
                for (const Rgb& bg : bgs)
                    for (const Rgb& tx : {rgb(t.text), rgb(sp.dim.c_str())})
                        w = std::min(w, contrast(tx, over(rgb(t.bg), sp.alpha, bg)));
                return w;
            };
            for (Material m : {Material::Frosted, Material::Clear}) {
                const Spec sp = spec(m, Profile::Premium, t);
                const double w = worst(sp, anyBackground());
                printf("%s vidro %s %s: alfa %.2f, pior contraste %.2f\n", w >= 4.5 ? "PASS" : "FAIL",
                       light ? "claro" : "escuro", m == Material::Clear ? "clear" : "frosted", sp.alpha, w);
                if (w < 4.5) ++failures;
            }
            const auto paper = light ? brightPaper : darkPaper;
            const Spec ad = spec(Material::Adaptive, Profile::Premium, t, paper);
            const double wa = worst(ad, paper);
            printf("%s vidro %s adaptive (papel %s): alfa %.2f, pior contraste %.2f\n", wa >= 4.5 ? "PASS" : "FAIL",
                   light ? "claro" : "escuro", light ? "claro" : "escuro", ad.alpha, wa);
            if (wa < 4.5) ++failures;
            check(ad.alpha <= spec(Material::Clear, Profile::Premium, t).alpha && ad.blur,
                  "adaptive sobre papel favorável é mais transparente que clear");
            check(spec(Material::Adaptive, Profile::Premium, t).alpha == spec(Material::Clear, Profile::Premium, t).alpha,
                  "adaptive sem medição = pior caso (igual a clear)");
            check(spec(Material::Frosted, Profile::Premium, t).alpha >= 0.75, "frosted >= 0.75");
            check(ad.alpha >= 0.35, "adaptive nunca abaixo de 0.35");
            check(legibleDim(t, 1.0, anyBackground()) == hex(rgb(t.textDim)),
                  "vidro opaco: o texto secundário é o do tema");
            check(spec(Material::Solid, Profile::Premium, t).alpha == 1.0 && !spec(Material::Solid, Profile::Premium, t).blur,
                  "solid é opaco");
            check(spec(Material::Clear, Profile::Performance, t).alpha == 1.0, "perfil desempenho = sólido");
            const Spec bal = spec(Material::Clear, Profile::Balanced, t);
            check(!bal.blur && bal.alpha >= 0.94 && bal.alpha < 1.0, "perfil equilibrado: translúcido sem desfoque");
        }
        check(material("adaptive") == Material::Adaptive && material("xyz") == Material::Liquid && material("frosted") == Material::Frosted &&
              profile("desempenho") == Profile::Performance && profile("") == Profile::Premium,
              "valores de material e perfil (desconhecido = omissão)");
        check(spec(Material::Liquid, Profile::Premium, nigor_appearance::tokens(false)).alpha == 1.0,
              "liquid é opaco para o compositor (o programa refrata o fundo)");
        Surface s; s.argb = true;
        check(s.pixel(nullptr, "#FF0000", 0.5) == 0x80800000ul && s.pixel(nullptr, "#141014") == 0xFF141014ul,
              "píxel ARGB pré-multiplicado");
    }
    printf("settings selftest: %d falhas\n", failures);
    return failures ? 1 : 0;
}

int main(int argc, char** argv) {
    bool probe = argc > 1 && !strcmp(argv[1], "--probe");
    if (argc > 1 && !strcmp(argv[1], "--selftest")) return selftest();
    parseInto(sysConfPath());
    parseInto(userConfPath());
    buildPages();
    // --pagina NOME: abre nessa página (a pesquisa do menu usa isto).
    for (int a = 1; a + 1 < argc; ++a)
        if (!strcmp(argv[a], "--pagina"))
            for (size_t k = 0; k < pages.size(); ++k)
                if (!strcasecmp(pages[k].name.c_str(), argv[a + 1]) ||
                    (pages[k].name == "Barra de tarefas" && !strcasecmp("Dock", argv[a + 1]))) curPage = (int)k;
    dpy = XOpenDisplay(nullptr);
    if (!dpy) { fprintf(stderr, "nigor-settings: sem display\n"); return 1; }
    scr = DefaultScreen(dpy);
    const auto monitor=nigor_display::primary(dpy);
    W=std::max(1,std::min(820,monitor.w-16)); H=std::max(1,std::min(640,monitor.h-80));
    font = nigor_text::open(dpy,13);
    titleFont = nigor_text::open(dpy,18,true);
    if (!font || !titleFont) { fprintf(stderr, "sem fonte\n"); return 1; }
    std::string theme = get("appearance", "theme", "dark");
    bool light = theme == "light";
    loadPalette(light);
    win = XCreateSimpleWindow(dpy, RootWindow(dpy, scr), monitor.x+(monitor.w-W)/2,
                              monitor.y+std::max(0,(monitor.h-H)/2-16), W, H, 1,
                              cBorder, cBg);
    XSetStandardProperties(dpy, win, "Definições do NigorOS", "nigor-settings",
                           None, nullptr, 0, nullptr);
    XClassHint ch{const_cast<char*>("nigor-settings"),
                  const_cast<char*>("Nigor-settings")};
    XSetClassHint(dpy, win, &ch);
    gc = XCreateGC(dpy, win, 0, nullptr);
    XSelectInput(dpy, win, ExposureMask | ButtonPressMask | StructureNotifyMask);
    XMapWindow(dpy, win);
    drawAll();
    if (probe) {
        printf("probe: %zu páginas desenhadas\n", pages.size());
        usleep(400000);
        return 0;
    }
    for (;;) {
        if (gGlass.wait() >= 0 && !XPending(dpy)) {   // vidro por refazer: espera só até lá
            pollfd pf{ConnectionNumber(dpy), POLLIN, 0};
            poll(&pf, 1, gGlass.wait());
            if (gGlass.due(dpy, win)) {
                cMuted = hexColor(gGlass.dim(nigor_appearance::tokens(nigor_appearance::light()).textDim), cText);
                drawAll();
            }
            if (!XPending(dpy)) continue;
        }
        XEvent ev;
        XNextEvent(dpy, &ev);
        gGlass.event(ev);
        if(ev.type==ConfigureNotify && ev.xconfigure.window==win) {
            gGlass.moved();
            W=std::max(1,ev.xconfigure.width);H=std::max(1,ev.xconfigure.height);scrollRows=0;drawAll();
        }
        if (ev.type == Expose) drawAll();
        if (ev.type == ButtonPress) {
            int mx = ev.xbutton.x, my = ev.xbutton.y;
            if(ev.xbutton.button==Button4 || ev.xbutton.button==Button5) {
                const int visible=std::max(1,(H-132)/(ROWH+8));
                scrollRows=std::clamp(scrollRows+(ev.xbutton.button==Button5?1:-1),0,
                    std::max(0,(int)pages[curPage].rows.size()-visible));
                colorPopupRow=-1;drawAll();continue;
            }
            int dummy = -1;
            if (colorPopupHit(mx, my, dummy)) { drawAll(); continue; }
            int nav = navAt(mx, my);
            if (nav >= 0) { curPage = nav; scrollRows=0; colorPopupRow = -1; drawAll(); continue; }
            int ri = rowAt(mx, my);
            if (ri < 0) continue;
            Row& r = pages[curPage].rows[ri];
            switch (r.type) {
                case TOGGLE: {
                    std::string oldValue = get(r.sec, r.key);
                    ref(r.sec, r.key) = oldValue == "true" ? "false" : "true";
                    saveAndApply(r.sec, r.key, oldValue);
                    break;
                }
                case STEPPER: {
                    std::string oldValue = get(r.sec, r.key);
                    int v = atoi(oldValue.c_str());
                    bool minus = mx < W - 200 + 20;
                    v += minus ? -r.step : r.step;
                    if (v < r.lo) v = r.lo;
                    if (v > r.hi) v = r.hi;
                    char b[16];
                    snprintf(b, sizeof b, "%d", v);
                    ref(r.sec, r.key) = b;
                    saveAndApply(r.sec, r.key, oldValue);
                    break;
                }
                case CHOICE: {
                    if (r.sec == "mime") {   // «abrir com»: muda o programa por omissão já
                        std::string& cur = ref(r.sec, r.key);
                        size_t i = 0;
                        while (i < r.options.size() && r.options[i] != cur) ++i;
                        const std::string next = r.options[(i + 1) % r.options.size()];
                        const pid_t pid = fork();
                        if (pid == 0) { execlp("xdg-mime", "xdg-mime", "default", next.c_str(), r.key.c_str(), (char*)nullptr); _exit(127); }
                        int st = 0;
                        if (pid > 0 && waitpid(pid, &st, 0) > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0) cur = next;
                        break;
                    }
                    std::string oldValue = get(r.sec, r.key);
                    const std::string& cur = oldValue;
                    size_t i = 0;
                    for (; i < r.options.size(); i++)
                        if (r.options[i] == cur) break;
                    const bool styleChanged = r.sec == "dock" && r.key == "style";
                    ref(r.sec, r.key) = r.options[i < r.options.size() ? (i + 1) % r.options.size() : 0];
                    saveAndApply(r.sec, r.key, oldValue);
                    if (styleChanged) {
                        buildPages();
                        scrollRows = 0;
                    }
                    break;
                }
                case COLOR:
                    colorPopupRow = (colorPopupRow == ri) ? -1 : ri;
                    break;
                case ACTION: {
                    if (r.sec == "page") {
                        for (size_t i = 0; i < pages.size(); ++i)
                            if (pages[i].name == r.key) { curPage = (int)i; scrollRows = 0; break; }
                        break;
                    }
                    if (r.key == "center") { openSecurityCenter(); break; }
                    if (r.sec == "run") { runDetached(r.unit); break; }
                    std::string oldValue = get(r.sec, r.key);
                    if (chooseWallpaper()) saveAndApply(r.sec, r.key, oldValue);
                    break;
                }
                case INFO:
                    break;
            }
            drawAll();
        }
    }
}

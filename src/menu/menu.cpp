// nigor-menu — menu Iniciar do NigorOS («Seda sobre laca»).
//
// Pesquisa no topo (escrever filtra logo), «Fixados» em grelha, «Todas as
// aplicações» lidas dos ficheiros .desktop (com os ícones reais do tema), e o
// utilizador e a energia no rodapé. Tokens de src/ui/appearance.h, texto Xft.
// Mantém do menu anterior: captura de teclado/rato, reencaminhamento das teclas
// de captura de ecrã para o nigor-hotkeys e a deteção da sessão live.
//
// uso: nigor-menu [--probe] | --selftest
//   --probe   mapeia, desenha e sai (sem capturar teclado/rato)
#include "../ui/display_geometry.h"
#include "../ui/appearance.h"
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <X11/extensions/shape.h>
#include "ember.h"
#include "text.h"
#include "glass.h"
#include "dynamic_glass.h"
#include "icon_image.h"
#include "screenshot_shortcuts.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <functional>
#include <fstream>
#include <iterator>
#include <linux/magic.h>
#include <pwd.h>
#include <grp.h>
#include <poll.h>
#include <set>
#include <sstream>
#include <string>
#include <sys/vfs.h>
#include <unistd.h>
#include <chrono>
#include <cmath>
#include <vector>

namespace {

using nigor_icon::Image;

// ---- fixados ----
struct Item {
    const char* label;
    const char* cmd;   // NULL = linha separadora
    int kind;          // 0 abrir, 1 reiniciar, 2 desligar
    int icon;          // ember::icon (sem ícone Red Velvet)
    const char* iconName = "";   // ícone Red Velvet (share/icons/hicolor)
};
// Os programas do NigorOS e o CyberSafe; Reiniciar/Desligar vão para o rodapé.
// As doze da referência aprovada (docs/conceito-red-velvet/02-menu-iniciar), em grelha de 6×2.
const Item allItems[] = {
    {"Ficheiros", "/nigor/bin/nigor-files", 0, 2, "nigor-files"},
    {"Navegador", "/nigor/bin/nigor-browser", 0, 1, "nigor-browser"},
    {"Terminal", "/usr/bin/xterm", 0, 0, "nigor-terminal"},
    {"Bloco de Notas", "/usr/bin/l3afpad", 0, 3, "nigor-notes"},
    {"Calculadora", "/nigor/bin/nigor-calculator", 0, 4, "nigor-calculator"},
    {"App Center", "/nigor/bin/nigor-appcenter", 0, 6, "nigor-appcenter"},
    {"Definições", "/nigor/bin/nigor-settings", 0, 5, "nigor-settings"},
    {"Segurança", "/nigor/bin/nigor-security-center", 0, 8, "nigor-security-center"},
    {"Monitor", "/nigor/bin/nigor-monitor", 0, 4, "nigor-monitor"},
    {"Documentos", "/nigor/bin/nigor-files \"$(xdg-user-dir DOCUMENTS)\"", 0, 2, "nigor-folder"},
    {"Imagens", "/nigor/bin/nigor-files \"$(xdg-user-dir PICTURES)\"", 0, 2, "nigor-folder"},
    {"Lixeira", "/nigor/bin/nigor-files trash:///", 0, 6, "nigor-trash"},
    {"", nullptr, 0, 0},
    {"Reiniciar", "systemctl reboot", 1, 7},
    {"Desligar", "systemctl poweroff", 2, 7},
};
std::vector<Item> items;

std::string decodeMountField(std::string value) {
    const std::pair<const char*,char> escapes[]={{"\\040",' '},{"\\011",'\t'},
                                                 {"\\012",'\n'},{"\\134",'\\'}};
    for (const auto& escape:escapes) {
        std::size_t at=0;
        while ((at=value.find(escape.first,at))!=std::string::npos) {
            value.replace(at,4,1,escape.second);
            ++at;
        }
    }
    return value;
}

bool hasArchisoBootMount(const std::string& mountInfo) {
    std::istringstream lines(mountInfo);
    std::string line;
    while (std::getline(lines,line)) {
        const std::size_t separator=line.find(" - ");
        if (separator==std::string::npos) continue;
        std::istringstream fields(line.substr(0,separator));
        std::string field,mountPoint;
        for (int index=0;index<=4;++index) {
            if (!(fields>>field)) { mountPoint.clear(); break; }
            if (index==4) mountPoint=decodeMountField(field);
        }
        if (mountPoint=="/run/archiso/bootmnt") return true;
    }
    return false;
}

bool isArchisoLive(const std::string& commandLine,const std::string& mountInfo,
                   bool overlayRoot) {
    std::istringstream args(commandLine);
    std::string token;
    bool hasBase=false;
    while (args>>token)
        if (token.rfind("archisobasedir=",0)==0 && token.size()>15) hasBase=true;
    return hasBase && overlayRoot && hasArchisoBootMount(mountInfo);
}

bool detectArchisoLive() {
    std::ifstream cmdFile("/proc/cmdline"),mountFile("/proc/self/mountinfo");
    if (!cmdFile || !mountFile) return false;
    std::string commandLine((std::istreambuf_iterator<char>(cmdFile)),{});
    std::string mountInfo((std::istreambuf_iterator<char>(mountFile)),{});
    struct statfs rootFs{};
    const bool overlayRoot=::statfs("/",&rootFs)==0 &&
        static_cast<unsigned long>(rootFs.f_type)==static_cast<unsigned long>(OVERLAYFS_SUPER_MAGIC);
    return isArchisoLive(commandLine,mountInfo,overlayRoot);
}

std::vector<Item> itemsFor(bool /* live */) { return {std::begin(allItems),std::end(allItems)}; }

// ======================= aplicações (puro, testado) =======================

struct App {
    std::string id, name, generic, keywords, exec, icon, cats;
    bool terminal = false;
    int kind = 0;              // 0 aplicação, 1 página das Definições, 2 ficheiro/pasta (só na pesquisa)
    int glyph = -1;            // fixados do NigorOS: ícone geométrico ember
    std::string foldName, foldExtra;
    Image img;
    bool imgTried = false;
};

// Minúsculas e sem acentos (Latin-1 do UTF-8), para «defini» encontrar «Definições».
std::string fold(const std::string& s) {
    static const char* kMap = "aaaaaaaceeeeiiiidnooooo ouuuuyts" "aaaaaaaceeeeiiiidnooooo ouuuuyty";
    std::string out;
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = (unsigned char)s[i];
        if (c < 0x80) { out += (char)std::tolower(c); ++i; continue; }
        const size_t n = nigor_text::step(s, i);
        if (n == 2) {
            const unsigned cp = ((c & 0x1Fu) << 6) | ((unsigned char)s[i + 1] & 0x3Fu);
            if (cp >= 0xC0 && cp <= 0xFF) { out += kMap[cp - 0xC0]; i += 2; continue; }
        }
        out.append(s, i, n);
        i += n;
    }
    return out;
}

// Exec= sem os códigos de campo (%f %u %F %U %i %c %k ...); %% fica %.
std::string stripFieldCodes(const std::string& exec) {
    std::string out;
    for (size_t i = 0; i < exec.size(); ++i) {
        if (exec[i] != '%') { out += exec[i]; continue; }
        if (i + 1 < exec.size() && exec[i + 1] == '%') { out += '%'; ++i; continue; }
        ++i;   // salta o código
    }
    // espaços repetidos que os códigos deixaram
    std::string clean;
    for (char c : out) if (!(c == ' ' && !clean.empty() && clean.back() == ' ')) clean += c;
    while (!clean.empty() && clean.back() == ' ') clean.pop_back();
    return clean;
}

// Lê uma entrada .desktop. Devolve false se não for uma aplicação para mostrar.
// `lang` (ex.: "pt_PT"): Name[pt_PT] > Name[pt] > Name.
bool parseDesktop(const std::string& text, const std::string& lang, App& app) {
    std::istringstream in(text);
    std::string line, section;
    std::map<std::string, std::string> kv;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        if (line[0] == '[') { section = line; continue; }
        if (section != "[Desktop Entry]") continue;
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = nigor_appearance::trim(line.substr(0, eq));
        if (!kv.count(k)) kv[k] = nigor_appearance::trim(line.substr(eq + 1));
    }
    auto get = [&](const std::string& key) {
        const std::string shortLang = lang.substr(0, lang.find('_'));
        for (const std::string& k : {key + "[" + lang + "]", key + "[" + shortLang + "]", key})
            if (kv.count(k) && !kv[k].empty()) return kv[k];
        return std::string();
    };
    auto yes = [&](const char* k) { return kv.count(k) && (kv[k] == "true" || kv[k] == "1"); };
    if (kv["Type"] != "Application" || yes("NoDisplay") || yes("Hidden")) return false;
    if (kv.count("OnlyShowIn")) return false;   // só para outros ambientes (GNOME, KDE...)
    app.name = get("Name");
    app.exec = stripFieldCodes(kv["Exec"]);
    if (app.name.empty() || app.exec.empty()) return false;
    app.generic = get("GenericName");
    app.keywords = get("Keywords");
    app.icon = kv["Icon"];
    app.cats = kv["Categories"];
    app.terminal = yes("Terminal");
    std::string first = app.exec.substr(0, app.exec.find(' '));
    first = first.substr(first.rfind('/') + 1);
    app.foldName = fold(app.name);
    app.foldExtra = fold(app.generic + " " + app.keywords + " " + first);
    return true;
}

// Categoria principal de um .desktop, com os nomes das categorias do menu.
std::string categoryLabel(const std::string& cats) {
    auto has = [&](const char* c) {
        const std::string k = std::string(c) + ";";
        return (";" + cats).find(";" + k) != std::string::npos || cats == c;
    };
    if (has("Game")) return "Jogos";
    if (has("Development")) return "Desenvolvimento";
    if (has("Graphics")) return "Criatividade";
    if (has("AudioVideo") || has("Audio") || has("Video")) return "Multimédia";
    if (has("Network")) return "Internet";
    if (has("Office")) return "Produtividade";
    if (has("Settings") || has("System")) return "Sistema";
    if (has("Utility") || has("Accessories")) return "Utilitários";
    return "Outras";
}

// Ficheiros recentes (~/.local/share/recently-used.xbel): só locais, o mais recente primeiro.
struct Recent { std::string path; time_t when = 0; };
std::vector<Recent> parseRecent(const std::string& xbel, size_t limit) {
    std::vector<Recent> out;
    for (size_t at = 0; (at = xbel.find("<bookmark ", at)) != std::string::npos; ++at) {
        const size_t end = xbel.find('>', at);
        const std::string tag = xbel.substr(at, end == std::string::npos ? std::string::npos : end - at);
        auto attr = [&](const char* name) {
            const std::string k = std::string(name) + "=\"";
            const size_t a = tag.find(k);
            if (a == std::string::npos) return std::string();
            const size_t b = tag.find('"', a + k.size());
            return b == std::string::npos ? std::string() : tag.substr(a + k.size(), b - a - k.size());
        };
        const std::string href = attr("href"), mod = attr("modified");
        if (href.rfind("file://", 0) != 0) continue;
        Recent r;
        for (size_t i = 7; i < href.size(); ++i) {
            if (href[i] == '%' && i + 2 < href.size() && std::isxdigit((unsigned char)href[i + 1]) && std::isxdigit((unsigned char)href[i + 2])) {
                r.path += (char)std::stoi(href.substr(i + 1, 2), nullptr, 16);
                i += 2;
            } else r.path += href[i];
        }
        struct tm t{};
        if (mod.size() >= 19 && strptime(mod.substr(0, 19).c_str(), "%Y-%m-%dT%H:%M:%S", &t)) r.when = timegm(&t);
        out.push_back(r);
    }
    std::stable_sort(out.begin(), out.end(), [](const Recent& a, const Recent& b) { return a.when > b.when; });
    if (out.size() > limit) out.resize(limit);
    return out;
}

// «Há 12 minutos», «Hoje, 11:08», «Ontem, 18:20» ou a data curta.
std::string relativeTime(time_t now, time_t when) {
    const long ago = (long)(now - when);
    if (ago < 60) return "Agora";
    if (ago < 3600) return "Há " + std::to_string(ago / 60) + (ago / 60 == 1 ? " minuto" : " minutos");
    struct tm n{}, w{};
    localtime_r(&now, &n);
    localtime_r(&when, &w);
    char hm[8];
    std::snprintf(hm, sizeof hm, "%02d:%02d", w.tm_hour, w.tm_min);
    struct tm y = n;
    y.tm_mday -= 1;
    mktime(&y);
    if (w.tm_year == n.tm_year && w.tm_yday == n.tm_yday) return std::string("Hoje, ") + hm;
    if (w.tm_year == y.tm_year && w.tm_yday == y.tm_yday) return std::string("Ontem, ") + hm;
    char d[16];
    std::snprintf(d, sizeof d, "%d/%d", w.tm_mday, w.tm_mon + 1);
    return d;
}

// Nome do programa de um Exec ("/usr/bin/xterm -e x" -> "xterm"), para os fixados não
// aparecerem outra vez na lista quando o mesmo programa também tem um .desktop.
std::string execBase(const std::string& exec) {
    std::string first = exec.substr(0, exec.find(' '));
    return first.substr(first.rfind('/') + 1);
}

// Pontuação de uma aplicação para a pesquisa `q` (já dobrada); -1 = não aparece.
// Início do nome > início de uma palavra do nome > dentro do nome > outros campos.
int score(const App& a, const std::string& q) {
    if (q.empty()) return 0;
    if (a.foldName.rfind(q, 0) == 0) return 100;
    for (size_t at = a.foldName.find(' '); at != std::string::npos; at = a.foldName.find(' ', at + 1))
        if (a.foldName.compare(at + 1, q.size(), q) == 0) return 80;
    if (a.foldName.find(q) != std::string::npos) return 60;
    if (a.foldExtra.find(q) != std::string::npos) return 30;
    // várias palavras: todas têm de aparecer
    std::istringstream words(q);
    std::string w;
    int found = 0, total = 0;
    while (words >> w) {
        ++total;
        found += a.foldName.find(w) != std::string::npos || a.foldExtra.find(w) != std::string::npos;
    }
    return total > 1 && found == total ? 20 : -1;
}

constexpr int kMaxFileHits = 8;
std::vector<int> search(const std::vector<App>& apps, const std::string& query) {
    const std::string q = fold(nigor_appearance::trim(query));
    std::vector<std::pair<int, int>> hits;
    int files = 0;
    for (int i = 0; i < (int)apps.size(); ++i) {
        const App& a = apps[(size_t)i];
        if (a.kind != 0 && q.empty()) continue;                 // sem pesquisa: só aplicações
        if (a.kind == 2 && (q.size() < 2 || files >= 4000)) continue;
        // Aplicações acima das definições, definições acima dos ficheiros (a mesma pontuação).
        if (const int s = score(a, q); s >= 0) { hits.push_back({s * 4 - a.kind, i}); files += a.kind == 2; }
    }
    // Ficheiros com a mesma pontuação: os mais perto da pasta pessoal primeiro (o Index lê
    // tudo, e as pastas de compilação fundas não devem tapar os documentos).
    auto depth = [&](int i) { const App& a = apps[(size_t)i]; return a.kind == 2 ? (int)std::count(a.generic.begin(), a.generic.end(), '/') + (a.generic != "pasta pessoal") : 0; };
    std::stable_sort(hits.begin(), hits.end(), [&](const auto& a, const auto& b) {
        if (a.first != b.first) return a.first > b.first;
        if (const int da = depth(a.second), db = depth(b.second); da != db) return da < db;
        return apps[(size_t)a.second].foldName < apps[(size_t)b.second].foldName;
    });
    std::vector<int> out;
    int shownFiles = 0;
    for (const auto& h : hits) {
        if (apps[(size_t)h.second].kind == 2 && ++shownFiles > kMaxFileHits) continue;
        out.push_back(h.second);
    }
    return out;
}

// Aspas simples para o sh: nomes de ficheiros nunca são interpretados pela shell.
std::string shellQuote(const std::string& s) {
    std::string out = "'";
    for (char ch : s) { if (ch == '\'') out += "'\\''"; else out += ch; }
    return out + "'";
}
// Páginas das Definições, com palavras que as pessoas usam para as procurar.
void addSettingsPages(std::vector<App>& apps) {
    if (access("/nigor/bin/nigor-settings", X_OK) != 0) return;
    static const char* const pages[][2] = {
        {"Personalização", "tema escuro claro cor destaque letra fonte aparencia"},
        {"Acessibilidade", "letra grande contraste teclado no ecra virtual ver mal"},
        {"Som", "volume audio colunas altifalante microfone saida entrada"},
        {"Rede e Wi-Fi", "wifi internet ligacao rede sem fios ethernet"},
        {"Bluetooth", "auscultadores comando dispositivos emparelhar"},
        {"Contas", "utilizador palavra-passe senha password nome conta"},
        {"Aplicações", "instalar remover desinstalar programas abrir com predefinidas omissao"},
        {"Atualizações", "atualizar update pacman sistema"},
        {"Pesquisa e privacidade", "index indice pesquisa procurar ficheiros excluir pastas privacidade"},
        {"Área de trabalho", "imagem de fundo wallpaper icones grelha"},
        {"Dock", "barra de tarefas posicao ocultar relogio"},
        {"Janelas", "molduras barra de titulo gelatina wobbly alt tab"},
        {"Sistema", "ecra ecras monitor resolucao segundo ecra hdmi sessao"},
        {"Segurança", "cybersafe antivirus firewall seguranca"},
    };
    for (const auto& pg : pages) {
        if (!std::strcmp(pg[0], "Segurança") && access("/usr/bin/cybersafe-nigor-status", X_OK) != 0) continue;
        App a;
        a.kind = 1;
        a.name = pg[0];
        a.generic = "Definições";
        a.exec = std::string("/nigor/bin/nigor-settings --pagina ") + shellQuote(pg[0]);
        a.glyph = 5;
        a.foldName = fold(a.name);
        a.foldExtra = fold(std::string("definicoes ") + pg[1]);
        apps.push_back(a);
    }
}
// Um ficheiro ou pasta como resultado da pesquisa.
void addFileEntry(std::vector<App>& apps, const std::string& home, const std::string& path, bool isDir) {
    const size_t slash = path.find_last_of('/');
    const std::string dir = path.substr(0, slash);
    App a;
    a.kind = 2;
    a.name = path.substr(slash + 1);
    a.generic = dir == home ? "pasta pessoal" : dir.size() > home.size() ? dir.substr(home.size() + 1) : dir;
    a.exec = "xdg-open " + shellQuote(path);   // pastas: o explorador por omissão (xdg-mime)
    a.glyph = isDir ? 2 : 3;
    a.foldName = fold(a.name);
    apps.push_back(a);
}
// Index: lê o índice que o nigor-index escreve em segundo plano (toda a pasta pessoal,
// com exclusões). Sem índice, cai na leitura direta: até 3 níveis e 4000 entradas.
// Devolve quantas entradas vieram do índice (0 = não havia).
size_t addIndexedFiles(std::vector<App>& apps, const std::string& home, const std::string& indexPath, size_t limit) {
    FILE* f = std::fopen(indexPath.c_str(), "r");
    if (!f) return 0;
    size_t n = 0;
    char line[4096];
    while (n < limit && std::fgets(line, sizeof line, f)) {
        std::string path(line);
        while (!path.empty() && path.back() == '\n') path.pop_back();
        const bool isDir = !path.empty() && path.back() == '/';
        if (isDir) path.pop_back();
        if (path.size() <= home.size() || path.compare(0, home.size() + 1, home + "/")) continue;
        addFileEntry(apps, home, path, isDir);
        ++n;
    }
    std::fclose(f);
    return n;
}
void addFiles(std::vector<App>& apps, const std::string& home) {
    int budget = 4000;
    std::function<void(const std::string&, int)> walk = [&](const std::string& dir, int depth) {
        DIR* d = opendir(dir.c_str());
        if (!d) return;
        while (dirent* e = readdir(d)) {
            if (budget <= 0) break;
            if (e->d_name[0] == '.') continue;
            const std::string path = dir + "/" + e->d_name;
            const bool isDir = e->d_type == DT_DIR;
            if (e->d_type != DT_DIR && e->d_type != DT_REG) continue;
            --budget;
            addFileEntry(apps, home, path, isDir);
            if (isDir && depth < 3) walk(path, depth + 1);
        }
        closedir(d);
    };
    walk(home, 1);
}

std::string userLang() {
    for (const char* v : {"LC_ALL", "LC_MESSAGES", "LANG"})
        if (const char* l = std::getenv(v); l && *l) {
            std::string s = l;
            return s.substr(0, s.find_first_of(".@"));
        }
    return "pt_PT";
}

// Fixados primeiro (ícones ember), depois os .desktop (o primeiro diretório ganha:
// os do utilizador substituem os do sistema), por nome.
std::vector<App> loadApps(int pinnedCount) {
    std::vector<App> apps;
    for (const Item& it : items) {
        if (!it.cmd || it.kind != 0) continue;
        // Fixado sem programa instalado não aparece (o CyberSafe é opcional no NigorOS).
        const std::string program = std::string(it.cmd).substr(0, std::string(it.cmd).find(' '));
        if (access(program.c_str(), X_OK) != 0) continue;
        if (!std::strcmp(it.cmd, "/nigor/bin/nigor-security-center") && access("/usr/bin/cybersafe-nigor-status", X_OK) != 0) continue;
        App a;
        a.name = it.label;
        a.exec = it.cmd;
        a.glyph = it.icon;
        a.icon = *it.iconName ? it.iconName : nigor_icon::redVelvetIcon(execBase(a.exec));
        a.foldName = fold(a.name);
        a.foldExtra = fold(std::string(it.cmd).substr(std::string(it.cmd).rfind('/') + 1));
        apps.push_back(a);
    }
    (void)pinnedCount;
    const char* home = std::getenv("HOME") ? std::getenv("HOME") : "";
    const char* xdg = std::getenv("XDG_DATA_HOME");
    const std::string dataHome = xdg && *xdg ? xdg : std::string(home) + "/.local/share";
    const std::string dirs[] = {dataHome + "/applications",
                                std::string(home) + "/.local/share/flatpak/exports/share/applications",
                                "/var/lib/flatpak/exports/share/applications", "/usr/local/share/applications",
                                "/usr/share/applications"};
    std::set<std::string> seen;
    std::vector<App> found;
    const std::string lang = userLang();
    for (const std::string& dir : dirs) {
        DIR* d = opendir(dir.c_str());
        if (!d) continue;
        while (dirent* e = readdir(d)) {
            const std::string f = e->d_name;
            if (f.size() < 9 || f.compare(f.size() - 8, 8, ".desktop") != 0 || !seen.insert(f).second) continue;
            std::ifstream in(dir + "/" + f);
            std::string text((std::istreambuf_iterator<char>(in)), {});
            App a;
            a.id = f;
            if (text.size() >= 64 * 1024 || !parseDesktop(text, lang, a)) continue;
            const auto pinned = std::find_if(apps.begin(), apps.end(), [&](const App& item) {
                return execBase(item.exec) == execBase(a.exec);
            });
            if (pinned == apps.end()) found.push_back(a);
            else if (pinned->id.empty() && execBase(pinned->exec) == a.id.substr(0, a.id.size() - 8))
                pinned->id = a.id;
        }
        closedir(d);
    }
    std::sort(found.begin(), found.end(), [](const App& a, const App& b) { return a.foldName < b.foldName; });
    apps.insert(apps.end(), found.begin(), found.end());
    return apps;
}

// ======================= janela =======================

Display* dpy = nullptr;
Window win = 0, root = 0;
GC gc = 0;
int scr = 0;
bool probe = false;
Atom aScreenshotRegistry, aScreenshotRequest, aScreenshotComplete;
Window capturePeer = None;
bool capturePending = false, peerGone = false;
long captureToken = 0;

int xError(Display* display, XErrorEvent* ev) {
    if (ev->error_code == BadWindow) {
        if (ev->resourceid == capturePeer) peerGone = true;
        return 0; // the dispatcher may exit during discovery/completion
    }
    char message[128];
    XGetErrorText(display, ev->error_code, message, sizeof message);
    fprintf(stderr, "nigor-menu: X11 %s (request=%u)\n", message, ev->request_code);
    return 0;
}

bool grabMenu() {
    const int keyboardStatus = XGrabKeyboard(dpy, root, True, GrabModeAsync,
                                             GrabModeAsync, CurrentTime);
    if (keyboardStatus != GrabSuccess) {
        fprintf(stderr, "nigor-menu: keyboard grab status=%d\n", keyboardStatus);
        return false;
    }
    int pointerStatus = AlreadyGrabbed;
    // The taskbar starts us on ButtonPress; its implicit pointer grab lasts
    // until release. The WM may also process that release asynchronously after
    // the server button state is clear. Allow 200 ms for that handoff, or up to
    // two seconds while a button is held; never proceed without a valid grab.
    for (int attempt = 0; attempt < 200; ++attempt) {
        pointerStatus = XGrabPointer(dpy, root, True,
            ButtonPressMask | ButtonReleaseMask | PointerMotionMask, GrabModeAsync, GrabModeAsync,
            None, None, CurrentTime);
        if (pointerStatus != AlreadyGrabbed) break;
        Window rr, child; int rx, ry, wx, wy; unsigned int buttons = 0;
        const bool held = XQueryPointer(dpy, root, &rr, &child, &rx, &ry,
            &wx, &wy, &buttons) &&
            (buttons & (Button1Mask | Button2Mask | Button3Mask |
                        Button4Mask | Button5Mask));
        if (!held && attempt >= 20) break;
        usleep(10000);
    }
    if (pointerStatus != GrabSuccess) {
        fprintf(stderr, "nigor-menu: pointer grab status=%d\n", pointerStatus);
        XUngrabKeyboard(dpy, CurrentTime);
        return false;
    }
    XSetInputFocus(dpy, win, RevertToParent, CurrentTime);
    return true;
}

bool requestScreenshot(const XKeyEvent& key) {
    Atom type = None; int format = 0;
    unsigned long count = 0, after = 0;
    unsigned char* data = nullptr;
    const unsigned long limit = 2 + 3 * screenshot_shortcuts::maxBindings;
    Window peer = None;
    bool matched = false;
    const unsigned int mods = key.state & screenshot_shortcuts::modifierMask;
    const int status = XGetWindowProperty(dpy, root, aScreenshotRegistry,
        0, static_cast<long>(limit), False, XA_CARDINAL,
        &type, &format, &count, &after, &data);
    if (status == Success && type == XA_CARDINAL && format == 32 && data &&
        count >= 2 && count <= limit && (count - 2) % 3 == 0 && after == 0) {
        const auto* values = reinterpret_cast<const unsigned long*>(data);
        if (values[0] == screenshot_shortcuts::version) {
            peer = static_cast<Window>(values[1]);
            for (unsigned long i = 2; i < count; i += 3)
                if (values[i] == key.keycode && values[i + 1] == mods &&
                    (values[i + 2] == screenshot_shortcuts::Full ||
                     values[i + 2] == screenshot_shortcuts::Region))
                    matched = true;
        }
    }
    if (data) XFree(data);
    if (!matched || !peer) return false;
    capturePeer = peer;
    peerGone = false;
    XWindowAttributes attrs{};
    if (!XGetWindowAttributes(dpy, peer, &attrs)) return false;
    XClassHint hint{};
    const bool hasClass = XGetClassHint(dpy, peer, &hint) != 0;
    const bool dispatcher = hasClass && hint.res_name && hint.res_class &&
        !strcmp(hint.res_name, "nigor-screenshot-dispatcher") &&
        !strcmp(hint.res_class, "NigorHotkeys");
    if (hint.res_name) XFree(hint.res_name);
    if (hint.res_class) XFree(hint.res_class);
    if (!dispatcher) return false;
    XSelectInput(dpy, peer, attrs.your_event_mask | StructureNotifyMask);
    XSync(dpy, False);
    if (peerGone) return false;
    captureToken = (captureToken + 1) & 0x7fffffff;
    if (!captureToken) captureToken = 1;
    capturePending = true;
    // Region selection needs the pointer/keyboard too. Keep our window mapped
    // while yielding both grabs, and suppress menu actions until completion.
    XUngrabPointer(dpy, CurrentTime);
    XUngrabKeyboard(dpy, CurrentTime);
    XSync(dpy, False);
    XEvent ev{};
    ev.xclient.type = ClientMessage;
    ev.xclient.window = peer;
    ev.xclient.message_type = aScreenshotRequest;
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = static_cast<long>(win);
    ev.xclient.data.l[1] = key.keycode;
    ev.xclient.data.l[2] = mods;
    ev.xclient.data.l[3] = captureToken;
    ev.xclient.data.l[4] = screenshot_shortcuts::version;
    XSendEvent(dpy, peer, False, NoEventMask, &ev);
    XFlush(dpy);
    return true;
}

bool finishScreenshot() {
    capturePending = false;
    const bool grabbed = grabMenu();
    if (!grabbed) fprintf(stderr, "nigor-menu: nao foi possivel retomar os grabs apos captura\n");
    return grabbed;
}


std::string cfg(const std::string& key) {
    return nigor_appearance::setting(key == "height" || key == "position" ? "taskbar" : "appearance", key);
}

// ---- estado ----
std::vector<App> apps;
int pinnedCount = 0;             // os primeiros `pinnedCount` de apps são os fixados
std::string query;
std::vector<int> results;        // índices em apps (pesquisa)
int sel = 0;                     // posição na lista navegável (ver targets())
int scroll = 0;                  // primeira linha visível da lista
int confirmKind = 0;             // 1 reiniciar, 2 desligar (ecrã de confirmação)
bool powerMenu = false;          // lista de energia (Bloquear, Suspender, Reiniciar, Desligar)
std::string category;            // lista por categoria («Todas» = todas as aplicações); vazio = início
std::vector<std::string> chips;  // categorias com aplicações, pela ordem do desenho
std::vector<Recent> recents;     // ficheiros recentes (até 6)
std::vector<Image> recentIcons;
nigor_text::Font fBold;
int mw = 460, mh = 600;
nigor_text::Font fBody, fSmall, fTitle;
struct Pal { unsigned long bg, surface, raised, sunken, outline, text, dim, accentFill, accent, error, sheen; } c{};
const nigor_appearance::Tokens* tk = nullptr;
nigor_glass::Surface surf;   // vidro quando o material e o compositor o permitem
nigor_liquid::Backdrop backdrop;
nigor_liquid::Params lens;
nigor_liquid::Glass liquid;  // Liquid Glass: o fundo refratado (só com surf.liquid)
double lensStrength = 1.0, pointerX = -1e9, pointerY = -1e9;   // animação e brilho do ponteiro
std::string accentHex;

// Alvos navegáveis pelo teclado: fixados (sem pesquisa) e depois a lista.
std::vector<int> targets() {
    std::vector<int> t;
    if (query.empty() && category.empty()) {          // início: a grelha das fixadas
        for (int i = 0; i < pinnedCount && i < (int)apps.size(); ++i) if (apps[(size_t)i].kind == 0) t.push_back(i);
    } else if (query.empty()) {                       // todas as aplicações, ou uma categoria
        for (int i = pinnedCount; i < (int)apps.size(); ++i)
            if (apps[(size_t)i].kind == 0 && (category == "Todas" || categoryLabel(apps[(size_t)i].cats) == category))
                t.push_back(i);
    } else {
        t = results;
    }
    return t;
}

// ---- desenho ----
struct Hit { int x, y, w, h, target; };   // target: índice em targets(); -1 reiniciar, -2 desligar
std::vector<Hit> hits;
constexpr int kCols = 6;   // grelha das fixadas, como na referência
int listTop = 0, listRows = 0, rowH = 0, tileH = 0;

// Ícone ARGB sobre o píxel de fundo, escrito por XPutPixel (o visual é TrueColor).
// Em vidro o fundo é pré-multiplicado e o alfa também se compõe.
void blit(Drawable d, const Image& img, int x, int y, unsigned long bgPixel) {
    Visual* v = surf.visual;
    XImage* xi = XCreateImage(dpy, v, (unsigned)surf.depth, ZPixmap, 0, nullptr,
                              (unsigned)img.w, (unsigned)img.h, 32, 0);
    if (!xi) return;
    xi->data = (char*)std::malloc((size_t)xi->bytes_per_line * (size_t)img.h);
    if (!xi->data) { XDestroyImage(xi); return; }
    auto shift = [](unsigned long m) { int s = 0; while (m && !(m & 1)) { m >>= 1; ++s; } return s; };
    const int rs = shift(v->red_mask), gs = shift(v->green_mask), bs = shift(v->blue_mask);
    // Sobre o vidro líquido o fundo muda píxel a píxel: lê-se do próprio vidro.
    const bool overGlass = liquid.ready() && bgPixel == c.surface;
    for (int yy = 0; yy < img.h; ++yy)
        for (int xx = 0; xx < img.w; ++xx) {
            // O vidro é calculado a meia resolução e desenhado ampliado: lê-se à mesma escala.
            const int lx = (x + xx) * liquid.w / std::max(1, mw), ly = (y + yy) * liquid.h / std::max(1, mh);
            const unsigned long bp = overGlass && lx >= 0 && ly >= 0 && lx < liquid.w && ly < liquid.h
                                         ? liquid.pixel(lx, ly) : bgPixel;
            const uint32_t bg = (uint32_t)((bp >> rs) & 255u) << 16 | (uint32_t)((bp >> gs) & 255u) << 8 |
                                (uint32_t)((bp >> bs) & 255u);
            const uint32_t bgA = surf.argb ? (uint32_t)(bp >> 24) & 255u : 255u;
            const uint32_t p = img.px[(size_t)yy * img.w + xx], a = p >> 24;
            auto mix = [&](int sh) { return (((p >> sh) & 255u) * a + ((bg >> sh) & 255u) * (255u - a)) / 255u; };
            const unsigned long outA = surf.argb ? (unsigned long)(a + bgA * (255u - a) / 255u) << 24 : 0;
            XPutPixel(xi, xx, yy, outA | ((unsigned long)mix(16) << rs) | ((unsigned long)mix(8) << gs) | ((unsigned long)mix(0) << bs));
        }
    XPutImage(dpy, d, gc, xi, 0, 0, x, y, (unsigned)img.w, (unsigned)img.h);
    XDestroyImage(xi);
}

// Ícone de uma aplicação numa caixa `box`: o do tema (PNG/XPM) ou o glifo geométrico.
void appIcon(Drawable d, App& a, int x, int y, int box, unsigned long ink, unsigned long bg) {
    if (!a.imgTried && !a.icon.empty()) {   // as fixadas também: o ícone Red Velvet antes do glifo
        a.imgTried = true;
        Image src;
        const std::string file = nigor_icon::iconFileForName(a.icon, box);
        if (!file.empty() && nigor_icon::loadImageFile(file, src)) a.img = nigor_icon::fitToBox(src, box);
    }
    if (a.img.ok()) { blit(d, a.img, x + (box - a.img.w) / 2, y + (box - a.img.h) / 2, bg); return; }
    ember::icon(dpy, d, gc, a.glyph >= 0 ? a.glyph : 6, x + (box - 16) / 2, y + (box - 16) / 2, ink);
}

void text(Drawable d, int x, int top, const std::string& s, unsigned long ink, const nigor_text::Font& f, int maxW) {
    XSetForeground(dpy, gc, ink);
    nigor_text::draw(dpy, d, gc, f, x, top + f.ascent, nigor_text::fit(dpy, f, s, maxW));
}

bool updateBackdrop() {
    if (!surf.liquid || !backdrop.due(liquid, lens, *tk, surf.argb)) return false;
    c.dim = surf.argb ? surf.pixel(dpy, liquid.dim.c_str()) : ember::color(dpy, liquid.dim.c_str());
    return true;
}

void draw() {
    using namespace nigor_appearance;
    hits.clear();
    const Pixmap buf = XCreatePixmap(dpy, win, (unsigned)mw, (unsigned)mh, (unsigned)surf.depth);
    if (liquid.ready()) {   // Liquid Glass: o fundo refratado, com a luz e o brilho do ponteiro
        nigor_liquid::light(liquid, lensStrength, pointerX / 2, pointerY / 2);
        backdrop.paint(buf, gc, liquid, surf);
    } else {
        ember::rounded(dpy, buf, gc, 0, 0, mw, mh, 0, c.outline);
        ember::rounded(dpy, buf, gc, 1, 1, mw - 2, mh - 2, r2 - 1, c.surface);
        // A fita no topo, como nos painéis da barra.
        ember::rounded(dpy, buf, gc, 0, 0, mw, 3, 0, c.accentFill);
        XSetForeground(dpy, gc, c.accent);
        XDrawLine(dpy, buf, gc, 0, 0, mw - 1, 0);
        nigor_glass::rim(dpy, buf, gc, surf, tk->bg, 1, 3, mw - 2, s3);   // vidro: luz logo abaixo da fita
    }
    const int pad = s4, inner = mw - 2 * pad;

    // rodapé: avatar, nome e conta à esquerda; bloquear, reiniciar e energia à direita
    const int btn = std::max(36, fBody.height() * 2 + s2);
    const int footH = btn + 2 * s4 - s1;
    const int footY = mh - footH;
    XSetForeground(dpy, gc, c.outline);
    XDrawLine(dpy, buf, gc, 1, footY, mw - 2, footY);
    if (!liquid.ready()) ember::rounded(dpy, buf, gc, 1, footY + 1, mw - 2, footH - 2, 0, c.bg);
    {
        const passwd* pw = getpwuid(getuid());
        std::string user = pw && pw->pw_gecos && *pw->pw_gecos ? pw->pw_gecos : pw ? pw->pw_name : "utilizador";
        user = user.substr(0, user.find(','));
        if (!user.empty()) user[0] = (char)std::toupper((unsigned char)user[0]);
        bool admin = false;
        if (const group* g = getgrnam("wheel"); g && pw)
            for (char** m = g->gr_mem; *m && !admin; ++m) admin = !std::strcmp(*m, pw->pw_name);
        const int av = btn - 2, ax = pad + s1, ay = footY + (footH - av) / 2;
        ember::rounded(dpy, buf, gc, ax - 2, ay - 2, av + 4, av + 4, av / 2 + 2, c.accent);
        ember::rounded(dpy, buf, gc, ax, ay, av, av, av / 2, c.accentFill);
        const std::string initial = user.substr(0, nigor_text::step(user, 0));
        text(buf, ax + (av - nigor_text::width(dpy, fBold, initial)) / 2, ay + (av - fBold.height()) / 2, initial, c.text, fBold, av);
        const int tx = ax + av + s3, ty = footY + (footH - fBold.height() - fSmall.height()) / 2;
        text(buf, tx, ty, user, c.text, fBold, inner / 2);
        text(buf, tx, ty + fBold.height(), admin ? "Conta local · Administrador" : "Conta local", c.dim, fSmall, inner / 2);
        // Três botões quadrados, da direita para a esquerda: energia (lista), reiniciar, bloquear.
        const int by = footY + (footH - btn) / 2;
        int bx = mw - pad - btn;
        for (int k = 0; k < 3; ++k, bx -= btn + s3) {
            const int target = k == 0 ? -5 : k == 1 ? -1 : -3;
            if (k == 0) ember::rounded(dpy, buf, gc, bx - 1, by - 1, btn + 2, btn + 2, r2 + 1, c.accent);
            ember::rounded(dpy, buf, gc, bx, by, btn, btn, r2, k == 0 && powerMenu ? c.accentFill : c.raised);
            const int cx = bx + btn / 2, cy = by + btn / 2, g = btn / 5;
            XSetForeground(dpy, gc, c.text);
            XSetLineAttributes(dpy, gc, 2, LineSolid, CapRound, JoinRound);
            if (k == 0) {          // energia: arco aberto em cima e a haste
                XDrawArc(dpy, buf, gc, cx - g, cy - g + 1, 2 * g, 2 * g, 120 * 64, 300 * 64);
                XDrawLine(dpy, buf, gc, cx, cy - g - 2, cx, cy);
            } else if (k == 1) {   // reiniciar: arco e a ponta da seta
                XDrawArc(dpy, buf, gc, cx - g, cy - g, 2 * g, 2 * g, 100 * 64, 290 * 64);
                XDrawLine(dpy, buf, gc, cx - g / 3, cy - g, cx + g / 3, cy - g - g / 3);
                XDrawLine(dpy, buf, gc, cx - g / 3, cy - g, cx + g / 4, cy - g + g / 2);
            } else {               // bloquear: corpo e asa
                XDrawRectangle(dpy, buf, gc, cx - g, cy - g / 4, 2 * g, g + g / 2);
                XDrawArc(dpy, buf, gc, cx - g * 2 / 3, cy - g - g / 3, g * 4 / 3, g * 4 / 3, 0, 180 * 64);
                XDrawLine(dpy, buf, gc, cx - g * 2 / 3, cy - g / 3 - 1, cx - g * 2 / 3, cy - g / 4);
                XDrawLine(dpy, buf, gc, cx + g * 2 / 3, cy - g / 3 - 1, cx + g * 2 / 3, cy - g / 4);
            }
            XSetLineAttributes(dpy, gc, 0, LineSolid, CapButt, JoinMiter);
            hits.push_back({bx, by, btn, btn, target});
        }
    }

    if (powerMenu && !confirmKind) {   // lista de energia, no lugar do conteúdo
        int y = 3 + pad;
        text(buf, pad, y, "Energia", c.text, fTitle, inner);
        y += fTitle.height() + s4;
        static const struct { const char* label; const char* detail; int target; } opts[] = {
            {"Bloquear", "Super+L · pede a palavra-passe para voltar", -3},
            {"Suspender", "bloqueia e poupa energia; volta onde estava", -4},
            {"Reiniciar", "fecha tudo e arranca de novo", -1},
            {"Desligar", "fecha tudo e desliga o computador", -2},
        };
        const int rowH = fBody.height() + fSmall.height() + 2 * s3;
        for (const auto& o : opts) {
            ember::rounded(dpy, buf, gc, pad, y, inner, rowH, r1, c.raised);
            text(buf, pad + s4, y + s3, o.label, o.target == -2 ? c.error : c.text, fBody, inner - 2 * s4);
            text(buf, pad + s4, y + s3 + fBody.height(), o.detail, c.dim, fSmall, inner - 2 * s4);
            hits.push_back({pad, y, inner, rowH, o.target});
            y += rowH + s2;
        }
        text(buf, pad, y + s2, "Esc volta atrás", c.dim, fSmall, inner);
    } else if (confirmKind) {   // confirmação de energia, no lugar do conteúdo
        const char* q = confirmKind == 1 ? "Reiniciar o NigorOS?" : "Desligar o NigorOS?";
        const int cy = (footY - (fTitle.height() + s4 + fBody.height() + 2 * s3)) / 2;
        text(buf, pad, cy, q, c.text, fTitle, inner);
        const char* yes = confirmKind == 1 ? "Reiniciar" : "Desligar";
        const int bh = fBody.height() + 2 * s2, by = cy + fTitle.height() + s4;
        int bx = pad;
        for (int k = 0; k < 2; ++k) {
            const char* label = k == 0 ? yes : "Cancelar";
            const int bw = nigor_text::width(dpy, fBody, label) + 2 * s4;
            ember::rounded(dpy, buf, gc, bx, by, bw, bh, r1, k == 0 ? c.accentFill : c.raised);
            text(buf, bx + s4, by + s2, label, c.text, fBody, bw);
            hits.push_back({bx, by, bw, bh, k == 0 ? -10 : -11});
            bx += bw + s2;
        }
        text(buf, pad, by + bh + s3, "Enter confirma · Esc cancela", c.dim, fSmall, inner);
    } else {
        const bool home = query.empty() && category.empty();
        int y = 3 + pad + s1;
        // pesquisa: pílula com contorno carmesim
        const int fieldH = fBody.height() + 2 * s3 + s2;
        ember::rounded(dpy, buf, gc, pad, y, inner, fieldH, fieldH / 2, c.accent);
        ember::rounded(dpy, buf, gc, pad + 1, y + 1, inner - 2, fieldH - 2, fieldH / 2 - 1, c.sunken);
        XSetForeground(dpy, gc, c.text);
        XSetLineAttributes(dpy, gc, 2, LineSolid, CapRound, JoinRound);
        const int gx = pad + s4, gy = y + (fieldH - 14) / 2;
        XDrawArc(dpy, buf, gc, gx, gy, 10, 10, 0, 360 * 64);
        XDrawLine(dpy, buf, gc, gx + 9, gy + 9, gx + 13, gy + 13);
        XSetLineAttributes(dpy, gc, 0, LineSolid, CapButt, JoinMiter);
        const int tx = gx + 14 + s3, tw = inner - (tx - pad) - s4;
        const int ty = y + (fieldH - fBody.height()) / 2;
        XSetForeground(dpy, gc, c.accent);
        if (query.empty()) {
            XFillRectangle(dpy, buf, gc, tx, ty, 2, (unsigned)fBody.height());
            text(buf, tx + s2, ty, "Pesquisar aplicações, ficheiros e definições", c.dim, fBody, tw - s2);
        } else {
            // mostra o fim do texto se não couber
            std::string shown = query;
            while (nigor_text::width(dpy, fBody, shown) > tw - 4 && !shown.empty())
                shown.erase(0, nigor_text::step(shown, 0));
            text(buf, tx, ty, shown, c.text, fBody, tw);
            XSetForeground(dpy, gc, c.accent);
            XFillRectangle(dpy, buf, gc, tx + nigor_text::width(dpy, fBody, shown) + 1, ty, 2, (unsigned)fBody.height());
        }
        y += fieldH + s4;

        // categorias: só as que têm aplicações
        if (query.empty()) {
            static const char* order[] = {"Produtividade", "Internet", "Multimédia", "Criatividade", "Sistema",
                                          "Desenvolvimento", "Jogos", "Utilitários", "Outras"};
            std::set<std::string> present;
            for (int i = pinnedCount; i < (int)apps.size(); ++i)
                if (apps[(size_t)i].kind == 0) present.insert(categoryLabel(apps[(size_t)i].cats));
            chips = {"Todas"};
            for (const char* o : order) if (present.count(o)) chips.push_back(o);
            const int ch = fSmall.height() + 2 * s2 + 2;
            int cx = pad;
            for (size_t i = 0; i < chips.size(); ++i) {
                const int cw = nigor_text::width(dpy, fSmall, chips[i]) + 2 * s3 + s1;
                if (cx + cw > pad + inner) break;
                const bool on = i == 0 ? (category.empty() || category == "Todas") : category == chips[i];
                ember::rounded(dpy, buf, gc, cx, y, cw, ch, ch / 2, on ? c.accentFill : c.raised);
                text(buf, cx + (cw - nigor_text::width(dpy, fSmall, chips[i])) / 2, y + (ch - fSmall.height()) / 2,
                     chips[i], on ? c.text : c.dim, fSmall, cw);
                hits.push_back({cx, y, cw, ch, -100 - (int)i});
                cx += cw + s2;
            }
            y += ch + s4;
        }

        const std::vector<int> tg = targets();
        const int listBottom = footY - s2;
        rowH = std::max(28, fBody.height()) + 2 * s1;
        if (home) {
            // Fixadas: grelha de 6, ícones Red Velvet de 56 px com o nome por baixo
            text(buf, pad + s1, y, "Fixadas", c.text, fBold, inner / 2);
            {
                const std::string all = "Todas as aplicações ›";
                const int aw = nigor_text::width(dpy, fSmall, all);
                text(buf, pad + inner - aw - s1, y + (fBold.height() - fSmall.height()) / 2, all, c.dim, fSmall, aw + 2);
                hits.push_back({pad + inner - aw - s2, y - s1, aw + s3, fBold.height() + s2, -50});
            }
            y += fBold.height() + s3;
            const int tileW = inner / kCols, icon = 56;
            tileH = s3 + icon + s2 + fSmall.height() + s3;
            for (int i = 0; i < pinnedCount && i < (int)tg.size(); ++i) {
                const int tx2 = pad + (i % kCols) * tileW, ty2 = y + (i / kCols) * tileH;
                const bool on = i == sel;
                if (on) {
                    ember::rounded(dpy, buf, gc, tx2 + 2, ty2, tileW - 4, tileH - s1, r2, c.outline);
                    ember::rounded(dpy, buf, gc, tx2 + 3, ty2 + 1, tileW - 6, tileH - s1 - 2, r2 - 1, c.raised);
                }
                appIcon(buf, apps[(size_t)tg[(size_t)i]], tx2 + (tileW - icon) / 2, ty2 + s3, icon, c.text, on ? c.raised : c.surface);
                const std::string label = nigor_text::fit(dpy, fSmall, apps[(size_t)tg[(size_t)i]].name, tileW - s2);
                text(buf, tx2 + (tileW - nigor_text::width(dpy, fSmall, label)) / 2, ty2 + s3 + icon + s2, label, c.text, fSmall, tileW);
                hits.push_back({tx2, ty2, tileW, tileH, i});
            }
            y += ((pinnedCount + kCols - 1) / kCols) * tileH + s4;
            // Recentes: duas colunas, ícone, nome e há quanto tempo
            text(buf, pad + s1, y, "Recentes", c.text, fBold, inner / 2);
            y += fBold.height() + s3;
            const int colW = (inner - s3) / 2, ri = 38, rh = ri + 2 * s2;
            if (recents.empty()) text(buf, pad + s2, y, "Sem ficheiros recentes", c.dim, fSmall, inner);
            const time_t now = time(nullptr);
            for (size_t i = 0; i < recents.size() && y + (int)(i / 2 + 1) * rh <= listBottom; ++i) {
                const int rx2 = pad + (int)(i % 2) * (colW + s3), ry2 = y + (int)(i / 2) * rh;
                if (i < recentIcons.size() && recentIcons[i].ok())
                    blit(buf, recentIcons[i], rx2 + s2 + (ri - recentIcons[i].w) / 2, ry2 + s2 + (ri - recentIcons[i].h) / 2, c.surface);
                const std::string name = recents[i].path.substr(recents[i].path.find_last_of('/') + 1);
                const int nx = rx2 + s2 + ri + s3, nh = fBody.height() + fSmall.height();
                text(buf, nx, ry2 + (rh - nh) / 2, name, c.text, fBody, colW - (nx - rx2) - s2);
                text(buf, nx, ry2 + (rh - nh) / 2 + fBody.height(), relativeTime(now, recents[i].when), c.dim, fSmall, colW - (nx - rx2) - s2);
                hits.push_back({rx2, ry2, colW, rh, -200 - (int)i});
            }
        } else {
            const std::string head = !query.empty() ? (results.empty() ? "Nada encontrado" : "Resultados · aplicações, definições e ficheiros")
                                   : category == "Todas" ? "Todas as aplicações · Esc volta ao início" : category + " · Esc volta ao início";
            text(buf, pad + s1, y, head, c.dim, fSmall, inner);
            y += fSmall.height() + s2;
            // lista (rolável)
            listTop = y;
            listRows = std::max(1, (listBottom - listTop) / rowH);
            const int count = (int)tg.size();
            scroll = std::clamp(scroll, 0, std::max(0, count - listRows));
            for (int r = 0; r < listRows && scroll + r < count; ++r) {
                const int ti = scroll + r;
                App& a = apps[(size_t)tg[(size_t)ti]];
                const int ry = listTop + r * rowH;
                const bool on = ti == sel;
                if (on) {
                    ember::rounded(dpy, buf, gc, pad - s1, ry, inner + 2 * s1, rowH - 2, r1, c.raised);
                    ember::rounded(dpy, buf, gc, pad - s1, ry + s1, 3, rowH - 2 - 2 * s1, 0, c.accentFill);
                }
                appIcon(buf, a, pad + s2, ry + (rowH - 2 - 24) / 2, 24, c.text, on ? c.raised : c.surface);
                text(buf, pad + s2 + 24 + s3, ry + (rowH - 2 - fBody.height()) / 2, a.name, c.text, fBody,
                     inner - 24 - 2 * s3 - (a.generic.empty() ? 0 : inner / 3));
                if (!a.generic.empty() && a.generic != a.name)
                    text(buf, mw - pad - inner / 3, ry + (rowH - 2 - fSmall.height()) / 2, a.generic, c.dim, fSmall, inner / 3 - s2);
                hits.push_back({pad, ry, inner, rowH, ti});
            }
            if (count > listRows) {   // barra de deslocamento
                const int trackH = listRows * rowH, thumbH = std::max(20, trackH * listRows / count);
                const int thumbY = listTop + (trackH - thumbH) * scroll / std::max(1, count - listRows);
                ember::rounded(dpy, buf, gc, mw - s2 - 3, thumbY, 3, thumbH, 1, c.outline);
            }
        }
    }
    XCopyArea(dpy, buf, win, gc, 0, 0, (unsigned)mw, (unsigned)mh, 0, 0);
    XFreePixmap(dpy, buf);
    XFlush(dpy);
}

// ---- máquina de estados do menu: CLOSED → OPENING → OPEN → CLOSING → CLOSED ----
// Uma só instância: quem tem a seleção _NIGOR_MENU_S0 é o menu aberto. Uma segunda
// instância (tecla Windows de novo, emblema, repetição) pede-lhe para fechar e sai:
// é isso que faz o toggle sem temporizadores. O estado é publicado na raiz em
// _NIGOR_MENU_STATE (1 OPENING, 2 OPEN, 3 CLOSING); sem dono da seleção é CLOSED,
// mesmo que um menu morto tenha deixado a propriedade (a barra confia na seleção).
enum MenuState { kClosed = 0, kOpening = 1, kOpen = 2, kClosing = 3 };
Atom aMenuSel = None, aMenuToggle = None, aMenuState = None;
Window selWin = None;
int winX = 0, winY = 0;   // posição final do menu (para a animação de fecho)
void setMenuState(MenuState st) {
    if (aMenuState == None) return;
    if (st == kClosed) XDeleteProperty(dpy, root, aMenuState);
    else {
        const unsigned long v = st;
        XChangeProperty(dpy, root, aMenuState, XA_CARDINAL, 32, PropModeReplace,
                        reinterpret_cast<const unsigned char*>(&v), 1);
    }
    XFlush(dpy);
}
// true = este processo é o menu; false = havia um aberto e já lhe foi pedido que fechasse.
bool claimMenu() {
    aMenuSel = XInternAtom(dpy, "_NIGOR_MENU_S0", False);
    aMenuToggle = XInternAtom(dpy, "_NIGOR_MENU_TOGGLE", False);
    aMenuState = XInternAtom(dpy, "_NIGOR_MENU_STATE", False);
    if (const Window owner = XGetSelectionOwner(dpy, aMenuSel); owner != None) {
        XEvent e{};
        e.xclient.type = ClientMessage;
        e.xclient.window = owner;
        e.xclient.message_type = aMenuToggle;
        e.xclient.format = 32;
        XSendEvent(dpy, owner, False, NoEventMask, &e);
        XFlush(dpy);
        return false;
    }
    selWin = XCreateSimpleWindow(dpy, root, -1, -1, 1, 1, 0, 0, 0);
    XSelectInput(dpy, selWin, PropertyChangeMask);
    XSetSelectionOwner(dpy, aMenuSel, selWin, CurrentTime);
    if (XGetSelectionOwner(dpy, aMenuSel) != selWin) return false;   // outro ganhou a corrida
    setMenuState(kOpening);
    return true;
}

// ---- estado partilhado com a barra (recuperado de 18/11) ----
Window previousActive = None;   // janela ativa antes de abrir o menu
Window readWindowProp(Window w, const char* name) {
    Atom got; int fmt = 0; unsigned long n = 0, after = 0; unsigned char* p = nullptr;
    Window v = None;
    if (XGetWindowProperty(dpy, w, XInternAtom(dpy, name, False), 0, 1, False, XA_WINDOW, &got, &fmt, &n,
                           &after, &p) == Success && p) {
        if (got == XA_WINDOW && fmt == 32 && n == 1) v = *reinterpret_cast<Window*>(p);
        XFree(p);
    }
    return v;
}
// Altura real da barra (_NIGOR_BAR_RECT): pode ser maior que a do settings.conf
// (gBar.minHeight da tipografia); ancorar pela config punha o menu sobre a barra.
int barEffectiveHeight(int configured) {
    Atom got; int fmt = 0; unsigned long n = 0, after = 0; unsigned char* p = nullptr;
    int height = configured;
    if (XGetWindowProperty(dpy, root, XInternAtom(dpy, "_NIGOR_BAR_RECT", False), 0, 5, False, XA_CARDINAL, &got,
                           &fmt, &n, &after, &p) == Success && p) {
        const auto* v = reinterpret_cast<unsigned long*>(p);
        if (got == XA_CARDINAL && fmt == 32 && n >= 4) {
            const unsigned long thickness = v[n == 5 && (v[4] == 2 || v[4] == 3) ? 2 : 3];
            if (thickness >= 18 && thickness <= 200) height = (int)thickness;
        }
        XFree(p);
    }
    return height;
}
void draw();
// Fechar sem abrir nada: CLOSING (desce e a lente perde força), devolve o foco à
// janela que estava ativa e CLOSED. Com o movimento desligado é imediato.
int closeMenu() {
    setMenuState(kClosing);
    const int ms = nigor_appearance::motionMs(nigor_appearance::kMotionFast, nigor_appearance::motion());
    if (ms > 0 && win && !probe) {
        using clock = std::chrono::steady_clock;
        const auto start = clock::now();
        for (;;) {
            const auto f0 = clock::now();
            const double t = std::chrono::duration<double, std::milli>(f0 - start).count() / ms;
            if (t >= 1) break;
            const double e = nigor_appearance::easeInCubic(t);
            lensStrength = 1 - 0.6 * e;
            const int y = winY + (int)std::lround(24 * e);
            XMoveWindow(dpy, win, winX, y);
            backdrop.move(winX, y, mw, mh);
            updateBackdrop();
            draw();
            XSync(dpy, False);
            const double used = std::chrono::duration<double, std::milli>(clock::now() - f0).count();
            if (used < 16) usleep((useconds_t)((16 - used) * 1000));
        }
        XUnmapWindow(dpy, win);
    }
    if (previousActive != None && previousActive != win) XSetInputFocus(dpy, previousActive, RevertToPointerRoot, CurrentTime);
    setMenuState(kClosed);
    return 0;
}

// ---- ações ----
void launch(const App& a) {
    if (probe) { std::fprintf(stderr, "probe: abriria '%s'\n", a.name.c_str()); std::exit(0); }
    // Sem esperar: o programa fica independente do menu (que sai a seguir).
    std::string cmd = a.terminal ? "xterm -e " + a.exec : a.exec;
    setMenuState(kClosed);   // abrir uma aplicação fecha o menu (sem animação: a app já vem)
    if (fork() == 0) {
        setsid();
        execl("/bin/sh", "sh", "-c", cmd.c_str(), (char*)nullptr);
        _exit(127);
    }
    _exit(0);
}
void lockScreen(bool thenSuspend) {
    if (probe) std::exit(0);
    if (fork() == 0) {
        setsid();
        execl("/nigor/bin/nigor-lock", "nigor-lock", thenSuspend ? "--suspender" : (char*)nullptr, (char*)nullptr);
        _exit(127);
    }
    _exit(0);
}
void power(int kind) {
    if (probe) std::exit(0);
    if (fork() == 0) {
        execl("/bin/sh", "sh", "-c", kind == 1 ? "systemctl reboot" : "systemctl poweroff", (char*)nullptr);
        _exit(127);
    }
    _exit(0);
}
void ensureVisible() {
    const int first = query.empty() && category.empty() ? pinnedCount : 0;
    if (sel < first) return;
    const int row = sel - first;
    if (row < scroll) scroll = row;
    if (row >= scroll + listRows) scroll = row - listRows + 1;
}
void move(int dx, int dy) {
    const int n = (int)targets().size();
    if (!n) return;
    if (query.empty() && category.empty()) {        // na grelha
        if (dx) sel = std::clamp(sel + dx, 0, n - 1);
        if (dy < 0) sel = sel - kCols >= 0 ? sel - kCols : sel;
        if (dy > 0) sel = sel + kCols < n ? sel + kCols : sel;
    } else {
        const int step = dy ? dy : dx;
        sel = std::clamp(sel + step, 0, n - 1);
    }
    ensureVisible();
}
bool filesLoaded = false;
void setQuery(const std::string& q) {
    query = q;
    if (!q.empty()) category.clear();   // escrever pesquisa em tudo
    // Os ficheiros só são lidos quando a pesquisa começa a sério: o menu abre sem esperar pelo disco.
    if (!filesLoaded && nigor_appearance::trim(q).size() >= 2) {
        filesLoaded = true;
        if (const char* home = std::getenv("HOME"); home && *home == '/') {
            const char* xc = std::getenv("XDG_CACHE_HOME");
            const std::string index = (xc && *xc == '/' ? std::string(xc) : std::string(home) + "/.cache") + "/nigor/index.txt";
            if (!addIndexedFiles(apps, home, index, 200000)) addFiles(apps, home);
            // Índice com mais de 15 minutos (ou nenhum): reconstrói em segundo plano para a próxima vez.
            struct stat st{};
            if (stat(index.c_str(), &st) != 0 || std::time(nullptr) - st.st_mtime > 15 * 60)
                if (fork() == 0) { setsid(); execl("/nigor/bin/nigor-index", "nigor-index", (char*)nullptr); _exit(127); }
        }
    }
    results = search(apps, query);
    sel = 0;
    scroll = 0;
}
void activateTarget(int t) {
    const std::vector<int> tg = targets();
    if (t >= 0 && t < (int)tg.size()) launch(apps[(size_t)tg[(size_t)t]]);
}


int selftest() {
    int pass = 0, fail = 0;
    auto check = [&](bool ok, const char* name) {
        std::printf("%s %s\n", ok ? "PASS" : "FAIL", name);
        if (ok) ++pass; else ++fail;
    };
    const std::string liveCmd = "BOOT_IMAGE=/vmlinuz archisobasedir=arch archisolabel=NIGOROS";
    const std::string liveMount = "36 25 7:0 / /run/archiso/bootmnt ro,nosuid,nodev - iso9660 /dev/sr0 ro\n";
    check(isArchisoLive(liveCmd, liveMount, true), "live requires archiso cmdline, boot mount and overlay root");
    check(!isArchisoLive("root=UUID=123 rw", liveMount, true), "installed cmdline hides installer");
    check(!isArchisoLive(liveCmd, "", true), "cmdline alone is not live");
    check(!isArchisoLive(liveCmd, liveMount, false), "boot mount without overlay root is not live");
    check(!isArchisoLive("archisobasedir=", liveMount, true), "empty archiso base is rejected");
    items = itemsFor(false);
    int pinned = 0;
    for (const Item& it : items) pinned += it.cmd && it.kind == 0;
    check(pinned == 12, "doze fixados em grelha 6×2, como na referência (Reiniciar e Desligar no rodapé)");
    check(std::strcmp(items[7].cmd, "/nigor/bin/nigor-security-center") == 0 && !std::strcmp(items[7].iconName, "nigor-security-center"),
          "Segurança fixada com o escudo Red Velvet");
    check(!std::strcmp(items[11].label, "Lixeira") && !std::strcmp(items[11].iconName, "nigor-trash"), "Lixeira fixada");
    check(categoryLabel("Network;WebBrowser;") == "Internet" && categoryLabel("AudioVideo;Player;") == "Multimédia" &&
              categoryLabel("Utility;") == "Utilitários" && categoryLabel("Development;IDE;") == "Desenvolvimento" &&
              categoryLabel("System;Settings;") == "Sistema" && categoryLabel("Office;") == "Produtividade" &&
              categoryLabel("Graphics;") == "Criatividade" && categoryLabel("Game;") == "Jogos" && categoryLabel("") == "Outras",
          "categorias do .desktop em português");
    {
        const std::string xbel = "<xbel><bookmark href=\"file:///home/u/Docs/a%20b.pdf\" modified=\"2026-12-03T14:21:00Z\"/>"
                                 "<bookmark href=\"https://x/y\" modified=\"2026-12-03T14:30:00Z\"/>"
                                 "<bookmark href=\"file:///home/u/n.txt\" modified=\"2026-12-03T14:25:00.123Z\"/></xbel>";
        const auto r = parseRecent(xbel, 6);
        check(r.size() == 2 && r[0].path == "/home/u/n.txt" && r[1].path == "/home/u/Docs/a b.pdf" && r[0].when > r[1].when,
              "recentes: só ficheiros locais, mais recente primeiro, %20 descodificado");
    }
    {
        struct tm n{}; n.tm_year = 126; n.tm_mon = 11; n.tm_mday = 3; n.tm_hour = 14; n.tm_min = 33; n.tm_isdst = -1;
        const time_t now = mktime(&n);
        struct tm a = n; a.tm_hour = 11; a.tm_min = 8;
        struct tm y = n; y.tm_mday = 2; y.tm_hour = 18; y.tm_min = 20;
        check(relativeTime(now, now - 12 * 60) == "Há 12 minutos" && relativeTime(now, now - 60) == "Há 1 minuto" &&
                  relativeTime(now, now - 10) == "Agora" && relativeTime(now, mktime(&a)) == "Hoje, 11:08" &&
                  relativeTime(now, mktime(&y)) == "Ontem, 18:20",
              "recentes: tempo relativo em português");
    }

    check(fold("Definições") == "definicoes" && fold("ÁGUA Ç") == "agua c" && fold("abc") == "abc",
          "pesquisa sem acentos nem maiúsculas");
    check(stripFieldCodes("firefox %u") == "firefox" && stripFieldCodes("app --x %F --y") == "app --x --y" &&
          stripFieldCodes("echo 100%%") == "echo 100%", "Exec sem códigos de campo");
    App a;
    check(parseDesktop("[Desktop Entry]\nType=Application\nName=Files\nName[pt]=Ficheiros\nGenericName=File Manager\n"
                       "Exec=pcmanfm %U\nIcon=system-file-manager\nKeywords=pasta;\n[Desktop Action x]\nName=Outro\n",
                       "pt_PT", a) &&
          a.name == "Ficheiros" && a.exec == "pcmanfm" && a.icon == "system-file-manager", ".desktop lido (nome em português)");
    App h;
    check(!parseDesktop("[Desktop Entry]\nType=Application\nName=X\nExec=x\nNoDisplay=true\n", "pt", h) &&
          !parseDesktop("[Desktop Entry]\nType=Application\nName=X\nExec=x\nOnlyShowIn=GNOME;\n", "pt", h) &&
          !parseDesktop("[Desktop Entry]\nType=Link\nName=X\nURL=y\n", "pt", h) &&
          !parseDesktop("[Desktop Entry]\nType=Application\nName=X\n", "pt", h), "escondidas e não-aplicações ficam de fora");
    std::vector<App> list(4);
    const char* names[4] = {"Editor de texto", "Navegador", "Terminal", "Definições"};
    for (int i = 0; i < 4; ++i) { list[(size_t)i].name = names[i]; list[(size_t)i].foldName = fold(names[i]); }
    list[2].foldExtra = fold("xterm consola");
    const auto r1 = search(list, "te");
    check(r1.size() == 2 && r1[0] == 2 && r1[1] == 0, "início do nome antes de início de palavra");
    check(search(list, "DEFINI") == std::vector<int>{3}, "maiúsculas e acentos ignorados");
    check(search(list, "consola") == std::vector<int>{2}, "palavras-chave e comando também contam");
    check(execBase("/usr/bin/xterm -e top") == "xterm" && execBase("pcmanfm") == "pcmanfm",
          "programa de um Exec (fixados sem duplicados)");
    check(search(list, "zzz").empty() && search(list, "").size() == 4, "sem resultados / tudo");
    check(search(list, "editor texto") == std::vector<int>{0}, "várias palavras: todas têm de aparecer");
    {
        std::vector<App> g(3);
        g[0].name = "Somador"; g[0].foldName = fold("Somador");
        g[1].kind = 1; g[1].name = "Som"; g[1].foldName = fold("Som"); g[1].foldExtra = fold("definicoes volume microfone");
        g[2].kind = 2; g[2].name = "som.mp3"; g[2].foldName = fold("som.mp3");
        const auto r = search(g, "som");
        check(r == std::vector<int>({0, 1, 2}), "pesquisa global: aplicações, depois definições, depois ficheiros");
        check(search(g, "volume") == std::vector<int>{1}, "definições pelas palavras do dia a dia");
        check(search(g, "").size() == 1 && search(g, "s").size() == 2, "sem pesquisa só aplicações; ficheiros a partir de 2 letras");
        std::vector<App> many(20);
        for (auto& a : many) { a.kind = 2; a.name = "relatorio"; a.foldName = "relatorio"; }
        check(search(many, "rel").size() == (size_t)kMaxFileHits, "no máximo 8 ficheiros");
        {   // Index: lê o ficheiro do nigor-index
            char tmpl[] = "/tmp/nigor-index-XXXXXX";
            const int fd = mkstemp(tmpl);
            const std::string idx = "/h/Docs/\n/h/Docs/fundo/relatorio.pdf\n/fora/x\n/h/a\n";
            check(fd >= 0 && write(fd, idx.data(), idx.size()) == (ssize_t)idx.size(), "index: ficheiro de ensaio");
            if (fd >= 0) close(fd);
            std::vector<App> ix;
            const size_t n = addIndexedFiles(ix, "/h", tmpl, 2);
            unlink(tmpl);
            check(n == 2 && ix.size() == 2 && ix[0].glyph == 2 && ix[0].name == "Docs" && ix[1].name == "relatorio.pdf" &&
                      ix[1].generic == "Docs/fundo",
                  "index: pastas e ficheiros fundos, fora da pasta pessoal ignorado, respeita o limite");
            check(addIndexedFiles(ix, "/h", "/nao/existe", 10) == 0, "index: sem índice devolve 0 (cai na leitura direta)");
            std::vector<App> dp;
            addFileEntry(dp, "/h", "/h/a/b/c/nota.txt", false);
            addFileEntry(dp, "/h", "/h/Docs/nota.md", false);
            check(search(dp, "nota") == std::vector<int>({1, 0}), "index: ficheiros mais perto da pasta pessoal primeiro");
        }
        check(shellQuote("a'b; rm -rf ~") == "'a'\\''b; rm -rf ~'", "nomes de ficheiros nunca chegam à shell");
    }
    std::printf("SUMMARY %d PASS %d FAIL\n", pass, fail);
    return fail ? 1 : 0;
}

}  // namespace

int main(int argc, char** argv) {
    for (int i = 1; i < argc; i++) {
        if (!std::strcmp(argv[i], "--selftest")) return selftest();
        if (!std::strcmp(argv[i], "--probe")) probe = true;
    }
    items = itemsFor(detectArchisoLive());
    dpy = XOpenDisplay(nullptr);
    if (!dpy) { std::fprintf(stderr, "nigor-menu: sem X\n"); return 1; }
    scr = DefaultScreen(dpy);
    root = RootWindow(dpy, scr);
    if (!probe && !claimMenu()) return 0;   // já havia um menu: pediu-lhe para fechar (toggle)
    nigor_icon::gColorDisplay = dpy;
    XSetErrorHandler(xError);
    aScreenshotRegistry = XInternAtom(dpy, screenshot_shortcuts::registry, False);
    aScreenshotRequest = XInternAtom(dpy, screenshot_shortcuts::request, False);
    aScreenshotComplete = XInternAtom(dpy, screenshot_shortcuts::complete, False);

    const std::string fs = cfg("font_size");
    const int px = std::clamp(fs.empty() ? 13 : std::atoi(fs.c_str()), 10, 20);
    // Proporções da referência: corpo a 15 e legendas a 13 quando a letra do sistema é 13.
    fBody = nigor_text::open(dpy, px + 2);
    fSmall = nigor_text::open(dpy, px);
    fTitle = nigor_text::open(dpy, nigor_appearance::headingTextSize(px), true);
    fBold = nigor_text::open(dpy, px + 2, true);
    if (!fBody || !fSmall || !fTitle) { std::fprintf(stderr, "nigor-menu: sem fonte\n"); return 1; }
    tk = &nigor_appearance::tokens(nigor_appearance::light());
    accentHex = cfg("accent_color");
    {   // o menu assenta sobre a barra, no canto: é aí que o Adaptive mede o papel de parede
        const auto m = nigor_display::primary(dpy);
        surf = nigor_glass::surface(dpy, scr, m.x, m.y + m.h / 3, 520, m.h * 2 / 3);
        nigor_text::target(surf.visual, surf.cmap);
    }
    auto col = [](const char* hex) { return surf.argb ? surf.pixel(dpy, hex) : ember::color(dpy, hex); };
    c = {col(tk->bg), col(tk->surface), col(tk->raised), col(tk->sunken), col(tk->outline), col(tk->text),
         col(surf.dim.empty() ? tk->textDim : surf.dim.c_str()), col(accentHex.empty() ? tk->accentFill : accentHex.c_str()), col(tk->accent),
         col(tk->error), col(tk->sheen)};
    if (surf.argb) c.surface = c.bg = surf.pixel(dpy, tk->bg, surf.alpha);   // o vidro tem o tom e o alfa da barra

    for (const Item& it : items) pinnedCount += it.cmd && it.kind == 0;
    apps = loadApps(pinnedCount);
    // As fixadas que carregaram de facto (sem programa instalado não aparecem): o prefixo com glifo.
    pinnedCount = 0;
    while (pinnedCount < (int)apps.size() && apps[(size_t)pinnedCount].glyph >= 0) ++pinnedCount;
    addSettingsPages(apps);
    {   // Recentes: os seis ficheiros mais recentes que ainda existem, com o ícone do tipo.
        const char* home = std::getenv("HOME");
        const char* xd = std::getenv("XDG_DATA_HOME");
        const std::string data = xd && *xd == '/' ? xd : std::string(home ? home : "") + "/.local/share";
        std::ifstream in(data + "/recently-used.xbel");
        const std::string xbel((std::istreambuf_iterator<char>(in)), {});
        for (const Recent& r : parseRecent(xbel, 40)) {
            struct stat st{};
            if (recents.size() >= 6 || stat(r.path.c_str(), &st) != 0) continue;
            recents.push_back(r);
            const auto dot = r.path.find_last_of('.');
            const std::string ext = dot == std::string::npos ? "" : r.path.substr(dot);
            const char* name = S_ISDIR(st.st_mode) ? "nigor-folder" : ext == ".sh" ? "nigor-terminal" :
                               ext == ".txt" || ext == ".md" || ext == ".log" || ext == ".conf" ? "nigor-notes" : "nigor-document";
            Image src, out;
            const std::string file = nigor_icon::iconFileForName(name, 38);
            if (!file.empty() && nigor_icon::loadImageFile(file, src)) out = nigor_icon::fitToBox(src, 38);
            recentIcons.push_back(out);
        }
    }
    results = search(apps, "");

    int barH = std::atoi(cfg("height").c_str());
    if (barH <= 0) barH = 30;
    barH = barEffectiveHeight(barH);
    previousActive = readWindowProp(root, "_NET_ACTIVE_WINDOW");
    const auto place = [&](int& x, int& y) {
        const auto m = nigor_display::primary(dpy);
        auto side = nigor_appearance::setting("dock", "position");
        if (side.empty()) side = cfg("position");
        const bool lateral = side == "left" || side == "right";
        if (nigor_appearance::setting("layout", "menu") == "anchor") {   // junto ao botão, como antes
            mw = std::clamp(460 + 2 * (px - 13) * 8, 1, std::max(1, m.w - (lateral ? barH : 0) - 16));
            mh = std::max(1, std::min(640, m.h - (lateral ? 0 : barH) - 16));
            x = m.x + (side == "left" ? barH + 8 : side == "right" ? m.w - mw - barH - 8 : 8);
            y = m.y + (lateral ? (m.h - mh) / 2 : side == "top" ? barH + 8 : m.h - barH - mh - 8);
            return;
        }
        // Ao centro (referência aprovada): 840×800 a 13 px, centrado na área livre acima da Dock.
        const int freeH = m.h - (lateral ? 0 : barH);
        mw = std::clamp(840 * px / 13, 1, std::max(1, m.w - (lateral ? barH : 0) - 32));
        mh = std::clamp(800 * px / 13, 1, std::max(1, freeH - 32));
        x = m.x + (m.w - mw) / 2;
        // Centrado no ecrã inteiro (como na referência), sem nunca tocar na Dock.
        y = m.y + (lateral ? (m.h - mh) / 2 : side == "top" ? std::max(barH + 16, (m.h - mh) / 2)
                                                             : std::min((m.h - mh) / 2, freeH - mh - 16));
    };
    int x = 0, y = 0;
    place(x, y);
    winX = x; winY = y;
    lens = nigor_liquid::preset(nigor_liquid::configuredMaterial("menu"));
    double buildMs = 0;
    const int randrBase = nigor_display::subscribe(dpy);
    XWindowAttributes rootAttrs{};
    XGetWindowAttributes(dpy, root, &rootAttrs);
    XSelectInput(dpy, root, rootAttrs.your_event_mask | StructureNotifyMask);
    XSetWindowAttributes swa{};
    swa.background_pixel = surf.liquid && surf.argb ? 0 : c.surface;
    swa.override_redirect = True;
    swa.event_mask = ExposureMask | KeyPressMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask;
    win = nigor_glass::create(dpy, root, x, y, mw, mh, surf, swa, CWBackPixel | CWOverrideRedirect | CWEventMask);
    nigor_glass::mark(dpy, win, surf);
    XClassHint ch{const_cast<char*>("nigor-menu"), const_cast<char*>("Nigor-menu")};
    XSetClassHint(dpy, win, &ch);
    XStoreName(dpy, win, "NigorOS Menu");
    gc = XCreateGC(dpy, win, 0, nullptr);
    XSetGraphicsExposures(dpy, gc, False);
    if (surf.liquid) {
        const auto started = std::chrono::steady_clock::now();
        backdrop.start(dpy, scr, win);
        backdrop.move(x, y, mw, mh);
        updateBackdrop();
        buildMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    }
    auto reshape = [&] {   // cantos dos painéis (r2); o vidro líquido em ARGB já traz os cantos no alfa
        if (liquid.ready() && surf.argb) return;
        const Pixmap mask = XCreatePixmap(dpy, win, (unsigned)mw, (unsigned)mh, 1);
        const GC mgc = XCreateGC(dpy, mask, 0, nullptr);
        XSetForeground(dpy, mgc, 0);
        XFillRectangle(dpy, mask, mgc, 0, 0, (unsigned)mw, (unsigned)mh);
        ember::rounded(dpy, mask, mgc, 0, 0, mw, mh, liquid.ready() ? (int)lens.radius : nigor_appearance::r2, 1);
        XShapeCombineMask(dpy, win, ShapeBounding, 0, 0, mask, ShapeSet);
        XFreeGC(dpy, mgc);
        XFreePixmap(dpy, mask);
    };
    reshape();
    // Abertura (perfil premium): sobe 24 px em 260 ms e a lente entra com mais
    // força e assenta como uma mola. Sem fade por _NET_WM_WINDOW_OPACITY: com o
    // picom, mudá-la a cada frame parou o Xorg 1,2 s (medido).
    const auto motion = nigor_appearance::motion();
    const bool reducedMotion = motion == nigor_appearance::Motion::Reduced;
    const double openMs = nigor_appearance::motionMs(nigor_appearance::kMotionBase, motion);
    const bool animateOpen = surf.animate && liquid.ready() && openMs > 0;
    if (animateOpen) {
        XMoveWindow(dpy, win, x, y + 24);
        draw();   // aquece: ícones lidos do disco antes do 1.º frame, não durante a animação
        XSync(dpy, False);
    }
    XMapRaised(dpy, win);
    // Enquanto o menu existir a barra não se esconde (a barra valida e limpa a reserva).
    {
        const unsigned long self = win;
        XChangeProperty(dpy, root, XInternAtom(dpy, "_NIGOR_BAR_HOLD", False), XA_WINDOW, 32, PropModeReplace,
                        reinterpret_cast<const unsigned char*>(&self), 1);
    }
    if (!probe && !grabMenu()) {
        std::fprintf(stderr, "nigor-menu: nao foi possivel capturar teclado/rato\n");
        return 1;
    }
    int frames = 0;
    double worstFrame = 0;
    if (animateOpen) {
        using clock = std::chrono::steady_clock;
        const auto start = clock::now();
        for (;;) {
            const auto f0 = clock::now();
            const double t = std::chrono::duration<double, std::milli>(f0 - start).count() / openMs;
            if (t >= 1) break;
            const double e = nigor_appearance::easeOutCubic(t);
            lensStrength = reducedMotion ? 1.0 : nigor_appearance::springSettle(t);
            const int frameY = y + (int)std::lround(24 * (1 - e));
            XMoveWindow(dpy, win, x, frameY);
            backdrop.move(x, frameY, mw, mh);
            updateBackdrop();
            draw();
            XSync(dpy, False);
            const double ms = std::chrono::duration<double, std::milli>(clock::now() - f0).count();
            worstFrame = std::max(worstFrame, ms);
            ++frames;
            if (ms < 16) usleep((useconds_t)((16 - ms) * 1000));
        }
        lensStrength = 1;
        XMoveWindow(dpy, win, x, y);
        backdrop.move(x, y, mw, mh);
        updateBackdrop();
    }
    setMenuState(kOpen);
    const auto d0 = std::chrono::steady_clock::now();
    draw();
    XSync(dpy, False);
    const double drawMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - d0).count();
    if (probe) {
        std::printf("probe: menu mapeado %dx%d com %d fixados e %zu aplicações\n", mw, mh, pinnedCount,
                    apps.size() - (size_t)pinnedCount);
        // Segundo desenho, já com os ícones em memória: o custo de cada redesenho.
        const auto d1 = std::chrono::steady_clock::now();
        draw();
        XSync(dpy, False);
        const double redrawMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - d1).count();
        std::printf("probe: 1.º desenho após mapear %.1f ms, redesenho %.1f ms\n", drawMs, redrawMs);
        if (surf.liquid)
            std::printf("probe: liquid %s, construir %.1f ms, desenhar %.1f ms, abertura %d frames (pior %.1f ms)\n",
                        surf.argb ? "argb" : "opaco", buildMs, drawMs, frames, worstFrame);
        XFlush(dpy);
        usleep(getenv("NIGOR_MENU_PROBE_MS") ? 1000 * std::atoi(getenv("NIGOR_MENU_PROBE_MS")) : 400000);
        return 0;
    }
    auto local = [&](int rx, int ry, int& lx, int& ly) {
        Window child = 0;
        XTranslateCoordinates(dpy, root, win, rx, ry, &lx, &ly, &child);
    };
    auto hitAt = [&](int lx, int ly) -> const Hit* {
        for (const Hit& h : hits)
            if (lx >= h.x && lx < h.x + h.w && ly >= h.y && ly < h.y + h.h) return &h;
        return nullptr;
    };
    int pressedTarget = -1, pressX = 0, pressY = 0;
    std::string pressedId;
    bool movingPanel = false;
    int dragX = 0, dragY = 0;
    for (;;) {
        if (updateBackdrop()) draw();
        if (!XPending(dpy) && backdrop.wait() >= 0) {
            pollfd ready{ConnectionNumber(dpy), POLLIN, 0};
            poll(&ready, 1, backdrop.wait());
            if (!XPending(dpy)) continue;
        }
        XEvent ev;
        XNextEvent(dpy, &ev);
        if (backdrop.event(ev)) continue;
        if (ev.type == ConfigureNotify && ev.xconfigure.window == win) {
            winX = ev.xconfigure.x;
            winY = ev.xconfigure.y;
        }
        if (ev.type == ClientMessage && ev.xclient.message_type == aMenuToggle) return closeMenu();
        if (ev.type == SelectionClear && ev.xselectionclear.selection == aMenuSel) return 0;
        if (nigor_display::changed(dpy, ev, randrBase)) {
            place(x, y);
            XMoveResizeWindow(dpy, win, x, y, (unsigned)mw, (unsigned)mh);
            backdrop.move(x, y, mw, mh);
            updateBackdrop();
            reshape();
            draw();
        }
        if (capturePending &&
            ((ev.type == DestroyNotify && ev.xdestroywindow.window == capturePeer) || peerGone)) {
            if (!finishScreenshot()) return 1;
            continue;
        }
        if (ev.type == ClientMessage && capturePending && ev.xclient.window == win &&
            ev.xclient.message_type == aScreenshotComplete && ev.xclient.format == 32 &&
            ev.xclient.data.l[0] == captureToken && ev.xclient.data.l[1] >= screenshot_shortcuts::Finished &&
            ev.xclient.data.l[1] <= screenshot_shortcuts::Busy &&
            ev.xclient.data.l[2] == screenshot_shortcuts::version &&
            static_cast<Window>(ev.xclient.data.l[3]) == capturePeer) {
            if (!finishScreenshot()) return 1;
            continue;
        }
        if (ev.type == Expose) draw();
        if (capturePending) continue;
        if (ev.type == KeyPress) {
            char buf[32];
            KeySym ks = 0;
            const int n = XLookupString(&ev.xkey, buf, sizeof buf, &ks, nullptr);
            if (ks != XK_Escape && requestScreenshot(ev.xkey)) continue;
            if (confirmKind) {
                if (ks == XK_Return || ks == XK_KP_Enter || ks == XK_s || ks == XK_S) power(confirmKind);
                confirmKind = 0;
                draw();
                continue;
            }
            if (powerMenu) {
                if (ks == XK_Escape) powerMenu = false;
                draw();
                continue;
            }
            // A tecla Windows fecha (o menu agarra o teclado: o nigor-hotkeys não a vê).
            if (ks == XK_Super_L || ks == XK_Super_R) return closeMenu();
            if (ks == XK_Escape) {
                if (!category.empty()) { category.clear(); sel = 0; scroll = 0; }
                else if (query.empty()) return closeMenu();
                else setQuery("");
            } else if (ks == XK_Return || ks == XK_KP_Enter) activateTarget(sel);
            else if (ks == XK_Up) move(0, -1);
            else if (ks == XK_Down) move(0, 1);
            else if (ks == XK_Left) move(-1, 0);
            else if (ks == XK_Right) move(1, 0);
            else if (ks == XK_Page_Down) { for (int i = 0; i < listRows; ++i) move(0, 1); }
            else if (ks == XK_Page_Up) { for (int i = 0; i < listRows; ++i) move(0, -1); }
            else if (ks == XK_BackSpace) {
                if (!query.empty()) {
                    size_t last = 0;
                    for (size_t i = 0; i < query.size(); i += nigor_text::step(query, i)) last = i;
                    setQuery(query.substr(0, last));
                }
            } else if (!(ev.xkey.state & (ControlMask | Mod1Mask | Mod4Mask)) && n > 0 &&
                       static_cast<unsigned char>(buf[0]) >= 0x20 && buf[0] != 0x7f) {
                // XLookupString dá Latin-1 (ç, ã...): passa a UTF-8 antes de juntar.
                if (query.size() < 120) setQuery(query + nigor_text::utf8(std::string(buf, (size_t)n)));
            } else continue;
            draw();
        } else if (ev.type == MotionNotify && movingPanel) {
            const auto monitor = nigor_display::containing(dpy, {ev.xmotion.x_root, ev.xmotion.y_root, 1, 1});
            winX = std::clamp(ev.xmotion.x_root - dragX, monitor.x, std::max(monitor.x, monitor.x + monitor.w - mw));
            winY = std::clamp(ev.xmotion.y_root - dragY, monitor.y, std::max(monitor.y, monitor.y + monitor.h - mh));
            XMoveWindow(dpy, win, winX, winY);
            backdrop.move(winX, winY, mw, mh);
        } else if (ev.type == ButtonRelease && ev.xbutton.button == Button1 && movingPanel) {
            movingPanel = false;
        } else if (ev.type == MotionNotify && !confirmKind) {
            int lx = 0, ly = 0;
            local(ev.xmotion.x_root, ev.xmotion.y_root, lx, ly);
            const Hit* h = hitAt(lx, ly);
            if (surf.animate && liquid.ready()) { pointerX = lx; pointerY = ly; }
            if (h && h->target >= 0 && h->target != sel) { sel = h->target; draw(); }
            else if (surf.animate && liquid.ready()) {   // o brilho do rebordo segue o ponteiro (≤ 60 por segundo)
                static auto last = std::chrono::steady_clock::time_point{};
                const auto now = std::chrono::steady_clock::now();
                if (now - last >= std::chrono::milliseconds(16)) { last = now; draw(); }
            }
        } else if (ev.type == ButtonRelease && ev.xbutton.button == Button1 && pressedTarget >= 0) {
            const int target = pressedTarget;
            pressedTarget = -1;
            const int dx = ev.xbutton.x_root - pressX, dy = ev.xbutton.y_root - pressY;
            if (dx * dx + dy * dy <= 36) {
                activateTarget(target);
                draw();
            } else if (pressedId.ends_with(".desktop")) {
                Window child;
                int x, y;
                if (XTranslateCoordinates(dpy, root, root, ev.xbutton.x_root, ev.xbutton.y_root, &x, &y, &child) && child) {
                    XWindowAttributes attr{};
                    const Atom cells = XInternAtom(dpy, "_NIGOR_BAR_CELLS", False);
                    Atom type = None; int format; unsigned long n, remaining; unsigned char* data = nullptr;
                    XGetWindowProperty(dpy, child, cells, 0, 1, False, XA_CARDINAL, &type, &format, &n, &remaining, &data);
                    if (data) XFree(data);
                    if (type == XA_CARDINAL && XGetWindowAttributes(dpy, child, &attr)) {
                        const Atom pin = XInternAtom(dpy, "_NIGOR_DOCK_PIN", False);
                        XChangeProperty(dpy, child, pin, XA_STRING, 8, PropModeReplace,
                                        reinterpret_cast<const unsigned char*>(pressedId.data()), (int)pressedId.size());
                        XEvent message{};
                        message.xclient = {ClientMessage, 0, False, dpy, child, pin, 32, {}};
                        message.xclient.data.l[0] = attr.width > attr.height ? x - attr.x : y - attr.y;
                        XSendEvent(dpy, child, False, NoEventMask, &message);
                        return closeMenu();
                    }
                }
            }
        } else if (ev.type == ButtonPress) {
            int lx = 0, ly = 0;
            local(ev.xbutton.x_root, ev.xbutton.y_root, lx, ly);
            if (ev.xbutton.button == Button4 || ev.xbutton.button == Button5) {
                scroll += ev.xbutton.button == Button5 ? 3 : -3;
                if (scroll < 0) scroll = 0;
                draw();
                continue;
            }
            if (lx < 0 || ly < 0 || lx >= mw || ly >= mh) return closeMenu();   // clique fora fecha
            if (ev.xbutton.button == Button1 && !confirmKind && ly < nigor_appearance::s4) {
                movingPanel = true;
                dragX = lx;
                dragY = ly;
                continue;
            }
            const Hit* h = hitAt(lx, ly);
            if (!h) continue;
            if (h->target >= 0 && !confirmKind && ev.xbutton.button == Button1) {
                pressedTarget = h->target;
                pressX = ev.xbutton.x_root;
                pressY = ev.xbutton.y_root;
                const auto options = targets();
                pressedId = h->target < (int)options.size() ? apps[options[h->target]].id : "";
            }
            else if (h->target <= -100 && h->target > -200 && -100 - h->target < (int)chips.size()) {
                const std::string& chosen = chips[(size_t)(-100 - h->target)];
                category = category == chosen ? "" : chosen;   // a categoria ativa outra vez: volta ao início
                sel = 0;
                scroll = 0;
            } else if (h->target == -50) { category = "Todas"; sel = 0; scroll = 0; }
            else if (h->target <= -200 && -200 - h->target < (int)recents.size()) {
                // Abrir o ficheiro com a aplicação associada; o menu fecha, como ao abrir uma aplicação.
                const std::string path = recents[(size_t)(-200 - h->target)].path;
                setMenuState(kClosed);
                if (fork() == 0) {
                    setsid();
                    execlp("gio", "gio", "open", path.c_str(), (char*)nullptr);
                    execlp("xdg-open", "xdg-open", path.c_str(), (char*)nullptr);
                    _exit(127);
                }
                _exit(0);
            }
            else if (h->target == -1 || h->target == -2) confirmKind = -h->target;
            else if (h->target == -5) powerMenu = !powerMenu;
            else if (h->target == -3) lockScreen(false);
            else if (h->target == -4) lockScreen(true);
            else if (h->target == -10) power(confirmKind);
            else if (h->target == -11) confirmKind = 0;
            draw();
        }
    }
}

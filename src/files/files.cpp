// nigor-files — explorador de ficheiros do NigorOS.
//
// uso: nigor-files [PASTA]     abre a pasta (por omissão, a pasta pessoal)
//      nigor-files --selftest
//
// Separadores (Ctrl+T, Ctrl+W, Ctrl+Tab), barra lateral com as pastas do utilizador,
// lista com nome, tamanho e data, filtro ao escrever, ocultos (Ctrl+H).
// Como no Windows: seleção múltipla (Ctrl+clique, Shift+clique, Ctrl+A), menu do clique
// direito (sobre ficheiros e sobre o vazio), mudar o nome no sítio (F2), cortar/copiar/colar
// (Ctrl+X/C/V, em segundo plano), eliminar para o Lixo (Delete, gio trash: recuperável),
// extrair (zip, 7z, tar.*, iso pelo bsdtar; rar pelo unrar), comprimir para ZIP, copiar
// caminho, abrir no terminal, propriedades (Alt+Enter), nova pasta (Ctrl+Shift+N) e novo
// documento de texto, «Abrir com…» (com «usar sempre»), arrastar para uma pasta ou para a
// barra lateral (Ctrl = copiar; para o Lixo = eliminar) e barra de progresso com «Cancelar».
// Nomes de ficheiros nunca passam por uma shell: tudo é execvp.
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>

#include "appearance.h"
#include "display_geometry.h"
#include "ember.h"
#include "dynamic_glass.h"
#include "text.h"
#include "red_velvet_icons.h"

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <chrono>
#include <fcntl.h>
#include <fstream>
#include <ftw.h>
#include <map>
#include <poll.h>
#include <set>
#include <string>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace {

// ======================= puro (testado) =======================
struct Entry {
    std::string name;
    bool dir = false;
    long long size = 0;
    time_t mtime = 0;
    mode_t mode = 0;
};

std::string lowerAscii(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}
// Pastas primeiro, depois por nome sem distinguir maiúsculas.
void sortEntries(std::vector<Entry>& v) {
    std::sort(v.begin(), v.end(), [](const Entry& a, const Entry& b) {
        if (a.dir != b.dir) return a.dir;
        const std::string la = lowerAscii(a.name), lb = lowerAscii(b.name);
        return la != lb ? la < lb : a.name < b.name;
    });
}
std::string humanSize(long long b) {
    const char* u[] = {"B", "KB", "MB", "GB", "TB"};
    double v = (double)b;
    int i = 0;
    while (v >= 1024 && i < 4) { v /= 1024; ++i; }
    char buf[32];
    std::snprintf(buf, sizeof buf, i == 0 ? "%.0f %s" : v < 10 ? "%.1f %s" : "%.0f %s", v, u[i]);
    std::string s = buf;
    std::replace(s.begin(), s.end(), '.', ',');
    return s;
}
std::string parentOf(const std::string& p) {
    if (p == "/") return "/";
    const size_t s = p.find_last_of('/');
    return s == 0 || s == std::string::npos ? "/" : p.substr(0, s);
}
std::string join(const std::string& dir, const std::string& name) { return dir == "/" ? "/" + name : dir + "/" + name; }
// «Nova pasta», «Nova pasta (2)», ... o primeiro que não existe em `taken`. Com extensão
// («Documento.txt»), o número vai antes dela: «Documento (2).txt».
std::string uniqueName(const std::string& base, const std::vector<std::string>& taken) {
    auto used = [&](const std::string& n) { return std::find(taken.begin(), taken.end(), n) != taken.end(); };
    if (!used(base)) return base;
    const size_t dot = base.find_last_of('.');
    const std::string stem = dot == std::string::npos || dot == 0 ? base : base.substr(0, dot);
    const std::string ext = dot == std::string::npos || dot == 0 ? "" : base.substr(dot);
    for (int i = 2;; ++i) {
        const std::string n = stem + " (" + std::to_string(i) + ")" + ext;
        if (!used(n)) return n;
    }
}
// O filtro aceita o nome em qualquer posição, sem maiúsculas.
bool matches(const Entry& e, const std::string& filter) {
    return filter.empty() || lowerAscii(e.name).find(lowerAscii(filter)) != std::string::npos;
}
std::string shortPath(const std::string& p, const std::string& home) {
    if (!home.empty() && p.compare(0, home.size(), home) == 0 && (p.size() == home.size() || p[home.size()] == '/'))
        return "~" + p.substr(home.size());
    return p;
}

// ---- arquivos comprimidos ----
// Extensão de arquivo reconhecida (a mais longa primeiro: «.tar.gz» antes de «.gz»); "" se não for.
std::string archiveExt(const std::string& name) {
    static const char* kExt[] = {".tar.gz", ".tar.xz", ".tar.bz2", ".tar.zst", ".tar.lz4", ".tar", ".tgz", ".txz",
                                 ".tbz2", ".tbz", ".tzst", ".zip", ".7z", ".rar", ".iso", ".cab", ".cpio", ".jar"};
    const std::string low = lowerAscii(name);
    for (const char* e : kExt) {
        const size_t n = std::strlen(e);
        if (low.size() > n && low.compare(low.size() - n, n, e) == 0) return low.substr(low.size() - n);
    }
    return "";
}
bool isArchive(const std::string& name) { return !archiveExt(name).empty(); }
// «Fotos.tar.gz» -> «Fotos» (a pasta para onde extrair).
std::string archiveStem(const std::string& name) {
    const std::string ext = archiveExt(name);
    return ext.empty() ? name : name.substr(0, name.size() - ext.size());
}
// Extrair `archive` para a pasta `dest` (que já existe). RAR pelo unrar; o resto pelo bsdtar.
std::vector<std::string> extractArgs(const std::string& archive, const std::string& dest) {
    if (archiveExt(archive) == ".rar") return {"unrar", "x", "-o-", "--", archive, dest + "/"};
    return {"bsdtar", "-x", "-f", archive, "-C", dest};
}
// Comprimir `names` (em `dir`) para `out`; o formato vem da extensão (-a: .zip -> ZIP).
std::vector<std::string> compressArgs(const std::string& dir, const std::vector<std::string>& names, const std::string& out) {
    std::vector<std::string> a{"bsdtar", "-a", "-c", "-f", out, "-C", dir, "--"};
    a.insert(a.end(), names.begin(), names.end());
    return a;
}
// Nome novo aceitável? "" se sim, senão a razão (para a barra de estado).
std::string renameProblem(const std::string& from, const std::string& to, const std::vector<std::string>& taken) {
    if (to.empty()) return "o nome não pode ficar vazio";
    if (to == "." || to == "..") return "esse nome está reservado";
    if (to.find('/') != std::string::npos) return "o nome não pode ter «/»";
    if (to.size() > 255) return "nome demasiado comprido";
    if (to != from && std::find(taken.begin(), taken.end(), to) != taken.end()) return "já existe «" + to + "» nesta pasta";
    return "";
}
// F2 como no Windows: fica escolhido o nome sem a extensão (num ficheiro) ou tudo (numa pasta).
size_t stemEnd(const std::string& name, bool dir) {
    const size_t dot = name.find_last_of('.');
    return dir || dot == std::string::npos || dot == 0 ? name.size() : dot;
}
// rwxr-xr-x
std::string permString(mode_t m) {
    std::string s;
    const char* rwx = "rwx";
    for (int i = 8; i >= 0; --i) s += (m >> i) & 1 ? rwx[(8 - i) % 3] : '-';
    return s;
}
// Tipo para mostrar: «Pasta», «Ficheiro PDF», «Ficheiro».
std::string typeName(const Entry& e) {
    if (e.dir) return "Pasta";
    if (isArchive(e.name)) return "Arquivo comprimido (" + archiveExt(e.name).substr(1) + ")";
    const size_t dot = e.name.find_last_of('.');
    if (dot == std::string::npos || dot == 0 || dot + 1 == e.name.size()) return "Ficheiro";
    std::string ext = e.name.substr(dot + 1);
    for (char& c : ext) c = (char)std::toupper((unsigned char)c);
    return "Ficheiro " + ext;
}
// ---- «Abrir com…» (especificação Desktop Entry) ----
// Exec= partido em argumentos: aspas duplas agrupam, «\» escapa dentro delas.
std::vector<std::string> splitExec(const std::string& exec) {
    std::vector<std::string> out;
    std::string cur;
    bool quoted = false, any = false;
    for (size_t i = 0; i < exec.size(); ++i) {
        const char c = exec[i];
        if (quoted && c == '\\' && i + 1 < exec.size()) { cur += exec[++i]; continue; }
        if (c == '"') { quoted = !quoted; any = true; continue; }
        if (!quoted && (c == ' ' || c == '\t')) {
            if (any || !cur.empty()) out.push_back(cur);
            cur.clear(); any = false;
            continue;
        }
        cur += c;
    }
    if (any || !cur.empty()) out.push_back(cur);
    return out;
}
// Argumentos para abrir `file` com esta linha Exec: %f %F %u %U viram o ficheiro (se não houver
// nenhum, vai no fim); os outros códigos de campo saem; «%%» é «%». Nunca passa por uma shell.
std::vector<std::string> execArgs(const std::string& exec, const std::string& file) {
    std::vector<std::string> out;
    bool placed = false;
    for (const std::string& tok : splitExec(exec)) {
        if (tok == "%f" || tok == "%F" || tok == "%u" || tok == "%U") { out.push_back(file); placed = true; continue; }
        std::string t;
        for (size_t i = 0; i < tok.size(); ++i) {
            if (tok[i] != '%' || i + 1 >= tok.size()) { t += tok[i]; continue; }
            const char k = tok[++i];
            if (k == '%') t += '%';
            else if (k == 'f' || k == 'F' || k == 'u' || k == 'U') { t += file; placed = true; }
            // %i %c %k %d %D %n %N %v %m: sem valor aqui
        }
        if (!t.empty()) out.push_back(t);
    }
    if (!placed) out.push_back(file);
    return out;
}
// Uma linha de mimeinfo.cache («tipo=a.desktop;b.desktop;») -> os ids para `mime`.
std::vector<std::string> cacheIds(const std::string& line, const std::string& mime) {
    std::vector<std::string> out;
    if (line.compare(0, mime.size() + 1, mime + "=") != 0) return out;
    std::string id;
    for (size_t i = mime.size() + 1; i <= line.size(); ++i) {
        if (i == line.size() || line[i] == ';' || line[i] == '\n') { if (!id.empty()) out.push_back(id); id.clear(); }
        else id += line[i];
    }
    return out;
}
struct AppEntry { std::string id, name, exec; };
// Lê um .desktop: nome (em português se houver), Exec; false se não for uma aplicação visível.
bool parseApp(const std::string& text, const std::string& id, AppEntry& out) {
    std::string section, name, namePt, exec, type;
    bool hide = false;
    size_t at = 0;
    while (at < text.size()) {
        size_t nl = text.find('\n', at);
        if (nl == std::string::npos) nl = text.size();
        std::string line = text.substr(at, nl - at);
        at = nl + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        if (line[0] == '[') { section = line; continue; }
        if (section != "[Desktop Entry]") continue;
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        if (k == "Name") name = v;
        else if (k == "Name[pt_PT]" || (k == "Name[pt]" && namePt.empty())) namePt = v;
        else if (k == "Exec") exec = v;
        else if (k == "Type") type = v;
        else if ((k == "NoDisplay" || k == "Hidden") && v == "true") hide = true;
    }
    if (type != "Application" || hide || exec.empty()) return false;
    out = {id, namePt.empty() ? name : namePt, exec};
    return !out.name.empty();
}
// Aceita ficheiros? (Exec com %f %F %u %U)
bool takesFiles(const std::string& exec) {
    return exec.find("%f") != std::string::npos || exec.find("%F") != std::string::npos ||
           exec.find("%u") != std::string::npos || exec.find("%U") != std::string::npos;
}
// Progresso (0..1) de uma cópia: o que já está no destino sobre o total; -1 sem total conhecido.
double progressOf(long long done, long long total) {
    if (total <= 0) return -1;
    return std::clamp((double)done / (double)total, 0.0, 1.0);
}
// Tamanho de um caminho (ficheiro ou pasta, sem seguir ligações).
long long g_treeBytes = 0;
long long treeSize(const std::string& path) {
    g_treeBytes = 0;
    nftw(path.c_str(), [](const char*, const struct stat* st, int type, FTW*) {
        if (type == FTW_F) g_treeBytes += st->st_size;
        return 0;
    }, 32, FTW_PHYS);
    return g_treeBytes;
}

// Nome para uma cópia quando o original já existe no destino (como no Windows):
// «foto.jpg» -> «foto - Cópia.jpg» -> «foto - Cópia (2).jpg»; pastas sem extensão.
std::string copyName(const std::string& name, bool dir, const std::vector<std::string>& taken) {
    auto used = [&](const std::string& n) { return std::find(taken.begin(), taken.end(), n) != taken.end(); };
    if (!used(name)) return name;
    const size_t dot = name.find_last_of('.');
    const bool ext = !dir && dot != std::string::npos && dot > 0;
    const std::string stem = ext ? name.substr(0, dot) : name, tail = ext ? name.substr(dot) : "";
    std::string n = stem + " - Cópia" + tail;
    for (int i = 2; used(n); ++i) n = stem + " - Cópia (" + std::to_string(i) + ")" + tail;
    return n;
}
// file:// com os caracteres reservados codificados (para arrastar para outras aplicações).
std::string fileUri(const std::string& path) {
    static const char* hex = "0123456789ABCDEF";
    std::string out = "file://";
    for (unsigned char c : path) {
        if (std::isalnum(c) || std::strchr("/-_.~", c)) out += (char)c;
        else { out += '%'; out += hex[c >> 4]; out += hex[c & 15]; }
    }
    return out;
}
// Caminho inicial: «trash:///» (atalho Lixeira da Dock) é a pasta do Lixo.
std::string startPath(const std::string& start, const std::string& home) {
    return start.rfind("trash:", 0) == 0 ? home + "/.local/share/Trash/files" : start;
}

// Tipo de um ficheiro pela extensão (painel de pré-visualização: sem lançar processos a cada desenho).
std::string kindOf(const std::string& name) {
    const auto dot = name.find_last_of('.');
    std::string ext = dot == std::string::npos || dot == 0 ? "" : name.substr(dot + 1);
    for (auto& ch : ext) ch = (char)std::tolower((unsigned char)ch);
    static const std::map<std::string, std::string> kinds{
        {"png", "Imagem PNG"}, {"jpg", "Imagem JPEG"}, {"jpeg", "Imagem JPEG"}, {"gif", "Imagem GIF"}, {"svg", "Imagem SVG"},
        {"webp", "Imagem WebP"}, {"pdf", "Documento PDF"}, {"txt", "Texto"}, {"md", "Texto Markdown"}, {"odt", "Documento de texto"},
        {"docx", "Documento Word"}, {"ods", "Folha de cálculo"}, {"xlsx", "Folha de cálculo"}, {"zip", "Arquivo comprimido"},
        {"gz", "Arquivo comprimido"}, {"xz", "Arquivo comprimido"}, {"7z", "Arquivo comprimido"}, {"rar", "Arquivo comprimido"},
        {"mp3", "Áudio MP3"}, {"ogg", "Áudio Ogg"}, {"flac", "Áudio FLAC"}, {"mp4", "Vídeo MP4"}, {"mkv", "Vídeo MKV"},
        {"sh", "Script de shell"}, {"exe", "Programa Windows"}, {"desktop", "Atalho de aplicação"}, {"iso", "Imagem de disco"}};
    const auto it = kinds.find(ext);
    return it == kinds.end() ? "Ficheiro" : it->second;
}

// Grelha: quantas colunas de `tile` px cabem (pelo menos uma).
int gridColumns(int width, int tile) { return std::max(1, width / std::max(1, tile)); }
// Primeiro item visível da grelha (sempre o início de uma linha) para que `sel` fique à vista.
int gridScroll(int sel, int scroll, int cols, int rows, int count) {
    cols = std::max(1, cols);
    rows = std::max(1, rows);
    int first = scroll / cols;
    const int r = std::max(0, sel) / cols;
    if (r < first) first = r;
    if (r >= first + rows) first = r - rows + 1;
    first = std::clamp(first, 0, std::max(0, (count + cols - 1) / cols - rows));
    return first * cols;
}

// Linha Path= de um .trashinfo (codificada em %XX) -> caminho original.
std::string trashInfoPath(const std::string& text) {
    const size_t at = text.find("\nPath=");
    if (at == std::string::npos) return "";
    std::string v = text.substr(at + 6, text.find('\n', at + 6) - at - 6), out;
    for (size_t i = 0; i < v.size(); ++i) {
        if (v[i] == '%' && i + 2 < v.size() && std::isxdigit((unsigned char)v[i + 1]) && std::isxdigit((unsigned char)v[i + 2])) {
            out += (char)std::stoi(v.substr(i + 1, 2), nullptr, 16);
            i += 2;
        } else out += v[i];
    }
    return out;
}

// Seleção com Shift: do âncora ao índice clicado, inclusive.
std::vector<int> rangeOf(int anchor, int to) {
    std::vector<int> v;
    for (int i = std::min(anchor, to); i <= std::max(anchor, to); ++i) v.push_back(i);
    return v;
}

std::vector<Entry> listDir(const std::string& path, bool hidden, bool& ok) {
    std::vector<Entry> out;
    DIR* d = opendir(path.c_str());
    ok = d != nullptr;
    if (!d) return out;
    while (dirent* e = readdir(d)) {
        if (!std::strcmp(e->d_name, ".") || !std::strcmp(e->d_name, "..")) continue;
        if (!hidden && e->d_name[0] == '.') continue;
        Entry en;
        en.name = e->d_name;
        struct stat st{};
        if (stat(join(path, en.name).c_str(), &st) == 0) {
            en.dir = S_ISDIR(st.st_mode);
            en.size = st.st_size;
            en.mtime = st.st_mtime;
            en.mode = st.st_mode;
        }
        out.push_back(en);
    }
    closedir(d);
    sortEntries(out);
    return out;
}

// Processo separado, sem shell, opcionalmente noutra pasta; não espera (SIGCHLD ignorado).
void spawn(const std::vector<std::string>& args, const std::string& cwd = "") {
    if (fork() == 0) {
        setsid();
        if (!cwd.empty() && chdir(cwd.c_str()) != 0) _exit(127);
        std::vector<char*> av;
        for (const auto& a : args) av.push_back(const_cast<char*>(a.c_str()));
        av.push_back(nullptr);
        execvp(av[0], av.data());
        _exit(127);
    }
}
// Corre argv e espera (para os ensaios). Devolve o código de saída (-1 se falhou).
int runWait(const std::vector<std::string>& args) {
    const pid_t pid = fork();
    if (pid == 0) {
        const int null = open("/dev/null", O_WRONLY);
        if (null >= 0) { dup2(null, 1); dup2(null, 2); }
        std::vector<char*> av;
        for (const auto& a : args) av.push_back(const_cast<char*>(a.c_str()));
        av.push_back(nullptr);
        execvp(av[0], av.data());
        _exit(127);
    }
    int st = 0;
    return pid > 0 && waitpid(pid, &st, 0) == pid && WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

// Corre argv e devolve o que escreveu (primeira linha, sem espaços nas pontas).
std::string firstLine(const std::vector<std::string>& args) {
    int fd[2];
    if (pipe(fd) != 0) return "";
    const pid_t pid = fork();
    if (pid == 0) {
        dup2(fd[1], 1);
        const int null = open("/dev/null", O_WRONLY);
        if (null >= 0) dup2(null, 2);
        close(fd[0]); close(fd[1]);
        std::vector<char*> av;
        for (const auto& a : args) av.push_back(const_cast<char*>(a.c_str()));
        av.push_back(nullptr);
        execvp(av[0], av.data());
        _exit(127);
    }
    close(fd[1]);
    std::string out;
    char buf[512];
    ssize_t n;
    while ((n = read(fd[0], buf, sizeof buf)) > 0) if (out.size() < 4096) out.append(buf, (size_t)n);
    close(fd[0]);
    if (pid > 0) waitpid(pid, nullptr, 0);
    out = out.substr(0, out.find('\n'));
    while (!out.empty() && (out.back() == ' ' || out.back() == '\r')) out.pop_back();
    return out;
}
// Aplicações para abrir um ficheiro do tipo `mime`: recomendadas (a predefinida primeiro, depois as
// que declaram o tipo) e as outras que aceitam ficheiros, por nome.
void appsFor(const std::string& mime, const std::string& home, std::vector<AppEntry>& rec, std::vector<AppEntry>& other) {
    rec.clear(); other.clear();
    const char* xd = std::getenv("XDG_DATA_HOME");
    const std::string dataHome = xd && *xd == '/' ? xd : home + "/.local/share";
    const std::vector<std::string> dirs{dataHome + "/applications", home + "/.local/share/flatpak/exports/share/applications",
                                       "/var/lib/flatpak/exports/share/applications", "/usr/local/share/applications",
                                       "/usr/share/applications"};
    std::map<std::string, AppEntry> all;   // id -> entrada (a primeira pasta ganha)
    std::vector<std::string> wanted;
    if (!mime.empty()) {
        const std::string def = firstLine({"xdg-mime", "query", "default", mime});
        if (!def.empty()) wanted.push_back(def);
    }
    for (const auto& dir : dirs) {
        std::ifstream cache(dir + "/mimeinfo.cache");
        for (std::string line; std::getline(cache, line);)
            for (const auto& id : cacheIds(line, mime))
                if (std::find(wanted.begin(), wanted.end(), id) == wanted.end()) wanted.push_back(id);
        DIR* dd = opendir(dir.c_str());
        if (!dd) continue;
        while (dirent* e = readdir(dd)) {
            const std::string id = e->d_name;
            if (id.size() < 9 || id.compare(id.size() - 8, 8, ".desktop") != 0 || all.count(id)) continue;
            std::ifstream in(dir + "/" + id);
            const std::string text((std::istreambuf_iterator<char>(in)), {});
            AppEntry a;
            if (text.size() < 64 * 1024 && parseApp(text, id, a)) all[id] = a;
            else all[id] = AppEntry{};   // escondida ou inválida: não deixa uma pasta de baixo mostrá-la
        }
        closedir(dd);
    }
    for (const auto& id : wanted)
        if (auto it = all.find(id); it != all.end() && !it->second.exec.empty()) rec.push_back(it->second);
    for (const auto& [id, a] : all) {
        if (a.exec.empty() || !takesFiles(a.exec)) continue;
        if (std::find_if(rec.begin(), rec.end(), [&](const AppEntry& r) { return r.id == id; }) != rec.end()) continue;
        if (id == "nigor-files.desktop") continue;
        other.push_back(a);
    }
    std::sort(other.begin(), other.end(), [](const AppEntry& a, const AppEntry& b) { return lowerAscii(a.name) < lowerAscii(b.name); });
}

int selftest() {
    int fail = 0, total = 0;
    auto check = [&](bool ok, const char* what) { ++total; std::printf("%s %s\n", ok ? "PASS" : "FAIL", what); fail += !ok; };
    std::vector<Entry> v{{"b.txt", false, 1, 0, 0}, {"Zeta", true, 0, 0, 0}, {"a.txt", false, 1, 0, 0}, {"alfa", true, 0, 0, 0}};
    sortEntries(v);
    check(v[0].name == "alfa" && v[1].name == "Zeta" && v[2].name == "a.txt" && v[3].name == "b.txt", "pastas primeiro, nomes sem maiúsculas");
    check(humanSize(512) == "512 B" && humanSize(1536) == "1,5 KB" && humanSize(50LL << 20) == "50 MB", "tamanhos legíveis");
    check(parentOf("/home/u/x") == "/home/u" && parentOf("/home") == "/" && parentOf("/") == "/", "pasta acima");
    check(join("/", "etc") == "/etc" && join("/a", "b") == "/a/b", "juntar caminhos");
    check(uniqueName("Nova pasta", {"Nova pasta", "Nova pasta (2)"}) == "Nova pasta (3)" && uniqueName("x", {}) == "x" &&
              uniqueName("Doc.txt", {"Doc.txt"}) == "Doc (2).txt",
          "nomes únicos (o número vai antes da extensão)");
    check(matches({"Relatório.PDF", false, 0, 0, 0}, "pdf") && !matches({"a", false, 0, 0, 0}, "b"), "filtro sem maiúsculas");
    check(shortPath("/home/u/Docs", "/home/u") == "~/Docs" && shortPath("/home/uu", "/home/u") == "/home/uu", "caminho curto");
    check(isArchive("Fotos.TAR.GZ") && archiveStem("Fotos.tar.gz") == "Fotos" && archiveStem("a.zip") == "a" &&
              !isArchive("nota.txt") && !isArchive(".zip") && archiveExt("x.tgz") == ".tgz",
          "arquivos: extensões (a mais longa primeiro) e nome da pasta");
    check(extractArgs("/d/a.zip", "/d/a") == std::vector<std::string>{"bsdtar", "-x", "-f", "/d/a.zip", "-C", "/d/a"} &&
              extractArgs("/d/b.RAR", "/d/b")[0] == "unrar",
          "extrair: bsdtar para zip/7z/tar, unrar para rar");
    check(compressArgs("/d", {"-x", "b"}, "/d/a.zip") ==
              std::vector<std::string>{"bsdtar", "-a", "-c", "-f", "/d/a.zip", "-C", "/d", "--", "-x", "b"},
          "comprimir: nomes depois de «--» (um ficheiro chamado «-x» não vira opção)");
    check(renameProblem("a", "", {}) != "" && renameProblem("a", "x/y", {}) != "" && renameProblem("a", "b", {"a", "b"}) != "" &&
              renameProblem("a", "a", {"a"}).empty() && renameProblem("a", "c", {"a", "b"}).empty() && renameProblem("a", "..", {}) != "",
          "mudar o nome: vazio, «/», «..» e repetido recusados");
    check(permString(0755) == "rwxr-xr-x" && permString(0640) == "rw-r-----", "permissões legíveis");
    check(typeName({"x.pdf", false, 0, 0, 0}) == "Ficheiro PDF" && typeName({"d", true, 0, 0, 0}) == "Pasta" &&
              typeName({"LEIA", false, 0, 0, 0}) == "Ficheiro",
          "tipo pelo nome");
    check(rangeOf(5, 2) == std::vector<int>({2, 3, 4, 5}), "Shift+clique: intervalo nos dois sentidos");
    check(splitExec("app --x \"a b\" \"c\\\"d\" %F") == std::vector<std::string>({"app", "--x", "a b", "c\"d", "%F"}),
          "abrir com: Exec partido como na especificação (aspas e escapes)");
    check(execArgs("gimp-3 %U", "/a b.png") == std::vector<std::string>({"gimp-3", "/a b.png"}) &&
              execArgs("vim", "/x") == std::vector<std::string>({"vim", "/x"}) &&
              execArgs("app --name=%c -i %i --f=%f", "/x") == std::vector<std::string>({"app", "--name=", "-i", "--f=/x"}),
          "abrir com: %f/%U viram o ficheiro (sem shell), sem campo vai no fim, %i %c saem");
    check(cacheIds("text/plain=l3afpad.desktop;vim.desktop;", "text/plain") ==
              std::vector<std::string>({"l3afpad.desktop", "vim.desktop"}) &&
              cacheIds("text/plainx=a.desktop;", "text/plain").empty(),
          "abrir com: aplicações do mimeinfo.cache para o tipo exato");
    {
        AppEntry ap;
        check(parseApp("[Desktop Entry]\nType=Application\nName=Editor\nName[pt]=Editor de texto\nExec=ed %f\n", "ed.desktop", ap) &&
                  ap.name == "Editor de texto" && ap.exec == "ed %f" &&
                  !parseApp("[Desktop Entry]\nType=Application\nName=X\nExec=x\nNoDisplay=true\n", "x.desktop", ap),
              "abrir com: nome em português e aplicações escondidas fora");
    }
    check(copyName("foto.jpg", false, {"foto.jpg"}) == "foto - Cópia.jpg" &&
              copyName("foto.jpg", false, {"foto.jpg", "foto - Cópia.jpg"}) == "foto - Cópia (2).jpg" &&
              copyName("Pasta.v2", true, {"Pasta.v2"}) == "Pasta.v2 - Cópia" && copyName("novo", false, {"x"}) == "novo",
          "colar com o mesmo nome: «- Cópia», como no Windows (nunca substitui)");
    check(fileUri("/home/u/a b%ç.txt") == "file:///home/u/a%20b%25%C3%A7.txt", "arrastar: caminho em file:// codificado");
    check(kindOf("a.PNG") == "Imagem PNG" && kindOf("r.pdf") == "Documento PDF" && kindOf("n.txt") == "Texto" &&
              kindOf("x.tar.gz") == "Arquivo comprimido" && kindOf("semextensao") == "Ficheiro", "tipo pela extensão, em português");
    check(gridColumns(930, 140) == 6 && gridColumns(100, 140) == 1, "grelha: colunas que cabem (pelo menos uma)");
    check(gridScroll(0, 0, 6, 3, 40) == 0 && gridScroll(25, 0, 6, 3, 40) == 12 && gridScroll(2, 18, 6, 3, 40) == 0 &&
              gridScroll(39, 0, 6, 3, 40) == 24 && gridScroll(5, 0, 6, 3, 4) == 0,
          "grelha: o item escolhido fica à vista e o início é sempre o de uma linha");
    check(startPath("trash:///", "/home/u") == "/home/u/.local/share/Trash/files" && startPath("/tmp", "/home/u") == "/tmp",
          "trash:/// abre a pasta do Lixo");
    check(trashInfoPath("[Trash Info]\nPath=/home/u/a%20b.txt\nDeletionDate=2026-12-03T10:00:00\n") == "/home/u/a b.txt",
          "desfazer: caminho original lido do .trashinfo");
    check(progressOf(50, 200) == 0.25 && progressOf(9, 0) == -1 && progressOf(300, 200) == 1, "progresso: fração limitada; sem total, indeterminado");
    check(stemEnd("foto.final.jpg", false) == 10 && stemEnd("Pasta.v2", true) == 8 && stemEnd(".bashrc", false) == 7,
          "F2: escolhe o nome sem a extensão (pastas e ocultos: tudo)");
    char tmpl[] = "/tmp/nigor-files-XXXXXX";
    bool ok = false;
    if (mkdtemp(tmpl)) {
        const std::string t = tmpl;
        mkdir((t + "/pasta").c_str(), 0700);
        if (FILE* f = std::fopen((t + "/.oculto").c_str(), "w")) std::fclose(f);
        if (FILE* f = std::fopen((t + "/a.txt").c_str(), "w")) { std::fputs("abc", f); std::fclose(f); }
        const auto l = listDir(t, false, ok);
        const auto h = listDir(t, true, ok);
        check(ok && l.size() == 2 && l[0].dir && l[1].size == 3 && h.size() == 3, "listar: ocultos só a pedido, tamanhos lidos");
        if (FILE* f = std::fopen((t + "/pasta/b.bin").c_str(), "w")) { std::fputs("12345", f); std::fclose(f); }
        check(treeSize(t + "/pasta") == 5 && treeSize(t + "/a.txt") == 3, "tamanho de pastas (para o progresso)");
        unlink((t + "/pasta/b.bin").c_str());
        // Comprimir e extrair a sério (bsdtar), ida e volta.
        const bool zipped = runWait(compressArgs(t, {"a.txt"}, t + "/a.zip")) == 0;
        mkdir((t + "/out").c_str(), 0700);
        const bool unzipped = zipped && runWait(extractArgs(t + "/a.zip", t + "/out")) == 0;
        struct stat st{};
        check(unzipped && stat((t + "/out/a.txt").c_str(), &st) == 0 && st.st_size == 3, "comprimir para ZIP e extrair (ida e volta)");
        unlink((t + "/out/a.txt").c_str()); rmdir((t + "/out").c_str()); unlink((t + "/a.zip").c_str());
        unlink((t + "/.oculto").c_str()); unlink((t + "/a.txt").c_str()); rmdir((t + "/pasta").c_str()); rmdir(t.c_str());
    }
    listDir("/nao/existe", false, ok);
    check(!ok, "pasta inexistente assinalada");
    std::printf("SUMMARY %d PASS %d FAIL\n", total - fail, fail);
    return fail != 0;
}

// ======================= janela =======================
struct Tab {
    std::string path;
    std::vector<std::string> back, fwd;
    std::vector<Entry> all, shown;
    std::string filter;
    int sel = 0, scroll = 0;        // cursor (o item com a fita)
    int anchor = 0;                 // início de uma seleção com Shift
    std::set<std::string> picked;   // seleção (nomes); vazia = só o cursor
    bool ok = true;
};

struct Place { const char* label; std::string path; };

std::string xdgDir(const std::string& home, const char* key, const char* fallback) {
    std::string conf = home + "/.config/user-dirs.dirs";
    if (const char* x = std::getenv("XDG_CONFIG_HOME"); x && *x == '/') conf = std::string(x) + "/user-dirs.dirs";
    if (FILE* f = std::fopen(conf.c_str(), "r")) {
        char line[1024];
        const std::string want = std::string("XDG_") + key + "_DIR=\"";
        while (std::fgets(line, sizeof line, f)) {
            std::string s(line);
            if (s.compare(0, want.size(), want)) continue;
            s = s.substr(want.size());
            s = s.substr(0, s.find('"'));
            if (s.compare(0, 5, "$HOME") == 0) s = home + s.substr(5);
            std::fclose(f);
            return s;
        }
        std::fclose(f);
    }
    return home + "/" + fallback;
}

// Ações do menu do clique direito (e dos atalhos equivalentes).
enum Act {
    A_Open, A_OpenTab, A_Cut, A_Copy, A_Paste, A_Rename, A_Trash, A_ExtractHere, A_ExtractTo, A_Zip,
    A_CopyPath, A_Terminal, A_Props, A_NewFolder, A_NewText, A_Refresh, A_Hidden, A_SelectAll, A_OpenWith, A_Undo
};
struct MenuItem { std::string label, keys; Act act; bool enabled = true, sepBefore = false; };

int run(const std::string& startArg) {
    Display* d = XOpenDisplay(nullptr);
    if (!d) return 1;
    signal(SIGCHLD, SIG_IGN);
    const char* h = std::getenv("HOME");
    const std::string home = h && *h == '/' ? h : "/";
    using namespace nigor_appearance;
    const std::string start = startPath(startArg, home);
    const Tokens& t = tokens(light());
    auto col = [&](const char* hex) { return ember::color(d, hex); };
    const std::string fs = setting("appearance", "font_size");
    const int px = std::clamp(fs.empty() ? 13 : std::atoi(fs.c_str()), 10, 20);
    nigor_text::Font body = nigor_text::open(d, px), small = nigor_text::open(d, std::max(10, px - 2)),
                     bold = nigor_text::open(d, px, true);
    if (!body || !small || !bold) return 1;

    const std::vector<Place> places{{"Pasta pessoal", home},
                                    {"Ambiente de trabalho", xdgDir(home, "DESKTOP", "Desktop")},
                                    {"Documentos", xdgDir(home, "DOCUMENTS", "Documents")},
                                    {"Transferências", xdgDir(home, "DOWNLOAD", "Downloads")},
                                    {"Imagens", xdgDir(home, "PICTURES", "Pictures")},
                                    {"Música", xdgDir(home, "MUSIC", "Music")},
                                    {"Vídeos", xdgDir(home, "VIDEOS", "Videos")},
                                    {"Lixo", home + "/.local/share/Trash/files"},
                                    {"Sistema", "/"}};

    std::vector<Tab> tabs(1);
    int cur = 0;
    bool hidden = false;
    std::vector<std::string> clip;   // caminhos copiados/cortados
    bool clipCut = false;
    std::string status;

    auto refilter = [&](Tab& tb) {
        tb.shown.clear();
        for (const auto& e : tb.all) if (matches(e, tb.filter)) tb.shown.push_back(e);
        tb.sel = std::clamp(tb.sel, 0, std::max(0, (int)tb.shown.size() - 1));
        std::set<std::string> still;   // a seleção só guarda o que ainda existe
        for (const auto& e : tb.shown) if (tb.picked.count(e.name)) still.insert(e.name);
        tb.picked.swap(still);
    };
    auto reload = [&](Tab& tb) { tb.all = listDir(tb.path, hidden, tb.ok); refilter(tb); };
    auto go = [&](Tab& tb, const std::string& p, bool record = true) {
        if (record && !tb.path.empty() && tb.path != p) { tb.back.push_back(tb.path); tb.fwd.clear(); }
        tb.path = p; tb.filter.clear(); tb.sel = 0; tb.anchor = 0; tb.scroll = 0; tb.picked.clear();
        reload(tb);
        status.clear();
    };
    {
        struct stat st{};
        go(tabs[0], !start.empty() && stat(start.c_str(), &st) == 0 && S_ISDIR(st.st_mode) ? start : home, false);
    }

    const auto mon = nigor_display::primary(d);
    // Referência: 1620×920 ao centro; vista em grelha com pré-visualização ([files] view=list: lista).
    int W = std::min(1620, mon.w - 80), H = std::min(920, mon.h - 160);
    bool grid = nigor_appearance::setting("files", "view") != "list";
    XSetWindowAttributes a{};
    a.background_pixel = col(t.surface);
    a.event_mask = ExposureMask | KeyPressMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask | StructureNotifyMask;
    const Window win = XCreateWindow(d, DefaultRootWindow(d), mon.x + (mon.w - W) / 2, mon.y + (mon.h - H) / 2, W, H, 0,
                                     CopyFromParent, InputOutput, CopyFromParent, CWBackPixel | CWEventMask, &a);
    {   // ao centro: pede a posição ao gestor de janelas (sem isto ia para a cascata)
        XSizeHints hints{};
        hints.flags = PPosition | USPosition;
        hints.x = mon.x + (mon.w - W) / 2; hints.y = mon.y + (mon.h - H) / 2;
        XSetWMNormalHints(d, win, &hints);
    }
    XStoreName(d, win, "Ficheiros");
    const Atom utf8 = XInternAtom(d, "UTF8_STRING", False);
    XChangeProperty(d, win, XInternAtom(d, "_NET_WM_NAME", False), utf8, 8, PropModeReplace, (const unsigned char*)"Ficheiros", 9);
    XClassHint ch{const_cast<char*>("nigor-files"), const_cast<char*>("Nigor-files")};
    XSetClassHint(d, win, &ch);
    Atom del = XInternAtom(d, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(d, win, &del, 1);
    XMapWindow(d, win);
    const GC gc = XCreateGC(d, win, 0, nullptr);
    nigor_appearance::subscribe(d);
    // «Copiar caminho»: o explorador fica dono da área de transferência e serve o texto.
    const Atom aClipboard = XInternAtom(d, "CLIPBOARD", False), aTargets = XInternAtom(d, "TARGETS", False);
    std::string clipboardText;
    // Arrastar para outras aplicações (protocolo XDND, versão 5; entregamos text/uri-list).
    auto atom = [&](const char* n) { return XInternAtom(d, n, False); };
    const Atom aAware = atom("XdndAware"), aEnter = atom("XdndEnter"), aPosition = atom("XdndPosition"),
               aStatus = atom("XdndStatus"), aLeave = atom("XdndLeave"), aDrop = atom("XdndDrop"),
               aFinished = atom("XdndFinished"), aXdndSel = atom("XdndSelection"), aCopy = atom("XdndActionCopy"),
               aUriList = atom("text/uri-list");
    struct Xdnd { Window target = None; int version = 0; bool accepted = false, dropped = false; std::string uris; } xd;
    // A janela mais funda com XdndAware no ponto (rx, ry) da raiz, que não seja a nossa.
    auto xdndTarget = [&](int rx, int ry, int& version) -> Window {
        const Window root = DefaultRootWindow(d);
        Window w = root, found = None;
        for (int depth = 0; depth < 8; ++depth) {
            int x = 0, y = 0;
            Window child = None;
            if (!XTranslateCoordinates(d, root, w, rx, ry, &x, &y, &child) || child == None) break;
            w = child;
            if (w == win) return None;
            Atom type = None; int fmt = 0; unsigned long n = 0, after = 0; unsigned char* data = nullptr;
            if (XGetWindowProperty(d, w, aAware, 0, 1, False, XA_ATOM, &type, &fmt, &n, &after, &data) == Success && data) {
                if (n == 1) { version = (int)*reinterpret_cast<Atom*>(data); found = w; }
                XFree(data);
                if (found) break;
            }
        }
        return found;
    };
    auto xdndSend = [&](Window to, Atom type, long l1, long l2, long l3, long l4) {
        XEvent e{};
        e.xclient.type = ClientMessage;
        e.xclient.window = to;
        e.xclient.message_type = type;
        e.xclient.format = 32;
        e.xclient.data.l[0] = (long)win;
        e.xclient.data.l[1] = l1; e.xclient.data.l[2] = l2; e.xclient.data.l[3] = l3; e.xclient.data.l[4] = l4;
        XSendEvent(d, to, False, NoEventMask, &e);
        XFlush(d);
    };

    const int rowH = body.height() + 2 * s2, tabH = small.height() + 2 * s2, toolH = body.height() + 2 * s2 + 2 * s2;
    const int sideW = std::max(180, nigor_text::width(d, body, "Ambiente de trabalho") + 16 + s1 + s2 + 2 * s3);
    auto listTop = [&] { return tabH + toolH + rowH; };   // separadores, ferramentas, cabeçalho
    const int tileW = 140, tileIcon = 64, tileH = s3 + tileIcon + s2 + body.height() + small.height() + s3;
    auto previewW = [&] { return W >= 1300 ? 330 : 0; };
    auto gridCols = [&] { return gridColumns(W - sideW - previewW() - 2 * s3, tileW); };
    auto gridRows = [&] { return std::max(1, (H - listTop() - small.height() - 2 * s2) / tileH); };
    auto visibleRows = [&] { return grid ? gridRows() * gridCols() : std::max(1, (H - listTop() - small.height() - 2 * s2) / rowH); };
    auto ensureVisible = [&](Tab& tb) {
        if (grid) { tb.scroll = gridScroll(tb.sel, tb.scroll, gridCols(), gridRows(), (int)tb.shown.size()); return; }
        const int vr = visibleRows();
        if (tb.sel < tb.scroll) tb.scroll = tb.sel;
        if (tb.sel >= tb.scroll + vr) tb.scroll = tb.sel - vr + 1;
        tb.scroll = std::clamp(tb.scroll, 0, std::max(0, (int)tb.shown.size() - vr));
    };
    // Áreas clicáveis, refeitas a cada desenho.
    // kind: 0 separador, 1 fechar sep., 2 novo sep., 3 voltar, 4 avançar, 5 acima, 6 lugar, 7 linha,
    //       8 item do menu, 9 vazio da lista, 10 fechar propriedades
    struct Hit { int x, y, w, h, kind, idx; };
    std::vector<Hit> hits;

    // Menu do clique direito, mudar o nome e propriedades (desenhados por cima, na própria janela).
    struct Menu { bool open = false; int x = 0, y = 0, hover = -1; std::vector<MenuItem> items; } menu;
    // caret: posição (bytes) do cursor; pick: o texto [0, pick) está escolhido (escrever substitui-o).
    struct Rename { bool on = false; std::string from, text; size_t caret = 0, pick = 0; } ren;
    auto beginRename = [&](const std::string& nm, bool dir) { ren = {true, nm, nm, stemEnd(nm, dir), stemEnd(nm, dir)}; };
    struct Props { bool on = false; std::vector<std::pair<std::string, std::string>> rows; std::string title; } props;
    // «Abrir com…»: recomendadas primeiro, depois as outras (índice único: rec, depois other).
    struct OpenWith { bool on = false, always = false; std::string file, mime; std::vector<AppEntry> rec, other; int hover = -1, scroll = 0; } ow;
    // Arrastar e largar: armado ao carregar numa linha; ativo depois de 6 px; alvo = pasta por baixo.
    struct Drag { bool armed = false, active = false, copy = false; int x0 = 0, y0 = 0, x = 0, y = 0; std::string target, targetLabel, deferPick; } drag;
    // Operação em segundo plano: total em bytes (-1: sem percentagem), destinos a medir, progresso.
    struct Job { bool cancelled = false; long long total = -1, done = 0; std::vector<std::string> dests; std::chrono::steady_clock::time_point started, measured; } job;

    auto isPicked = [&](const Tab& tb, int i) {
        return tb.picked.empty() ? i == tb.sel : tb.picked.count(tb.shown[(size_t)i].name) > 0;
    };
    // Nomes selecionados (pela ordem da lista); sem seleção, o item do cursor.
    auto pickedNames = [&](const Tab& tb) {
        std::vector<std::string> v;
        for (int i = 0; i < (int)tb.shown.size(); ++i) if (isPicked(tb, i)) v.push_back(tb.shown[(size_t)i].name);
        return v;
    };
    auto pickedPaths = [&](const Tab& tb) {
        std::vector<std::string> v;
        for (const auto& n : pickedNames(tb)) v.push_back(join(tb.path, n));
        return v;
    };

    pid_t busy = 0;
    std::string busyDone;
    nigor_liquid::LiveWindowGlass glass{"files"};   // o vidro do menu Iniciar sobre o papel de parede
    // Miniaturas dos PNG (até 1024 px e 4 MB, o limite do descodificador), guardadas por caminho e tamanho.
    struct Thumb { nigor_icon::Image img; int w = 0, h = 0; time_t mtime = 0; };
    std::map<std::string, Thumb> thumbs;
    auto paintThumb = [&](Drawable dst, const std::string& path, const Entry& e, int x, int y, int box, int* ow = nullptr, int* oh = nullptr) {
        if (e.dir || kindOf(e.name) != "Imagem PNG") return false;
        const std::string key = path + "@" + std::to_string(box);
        auto it = thumbs.find(key);
        if (it == thumbs.end() || it->second.mtime != e.mtime) {
            Thumb th;
            th.mtime = e.mtime;
            nigor_icon::Image src;
            if (nigor_icon::loadImageFile(path, src)) { th.w = src.w; th.h = src.h; th.img = nigor_icon::fitToBox(src, box); }
            if (thumbs.size() > 400) thumbs.clear();
            it = thumbs.insert_or_assign(key, std::move(th)).first;
        }
        const Thumb& th = it->second;
        if (!th.img.ok()) return false;
        if (ow) { *ow = th.w; *oh = th.h; }
        // Compõe o alfa sobre a superfície e escreve opaco (o fundo da grelha é sólido).
        const auto bg = nigor_glass::rgb(t.raised);
        std::vector<uint32_t> px(th.img.px.size());
        for (size_t k = 0; k < px.size(); ++k) {
            const uint32_t p = th.img.px[k], a = p >> 24;
            auto mix = [&](int sh, double b) { return (uint32_t)((((p >> sh) & 255u) * a + (uint32_t)(b * 255) * (255u - a)) / 255u); };
            px[k] = mix(16, bg.r) << 16 | mix(8, bg.g) << 8 | mix(0, bg.b);
        }
        XImage* img = XCreateImage(d, DefaultVisual(d, DefaultScreen(d)), DefaultDepth(d, DefaultScreen(d)), ZPixmap, 0,
                                   reinterpret_cast<char*>(px.data()), th.img.w, th.img.h, 32, 0);
        if (!img) return false;
        XPutImage(d, dst, gc, img, 0, 0, x + (box - th.img.w) / 2, y + (box - th.img.h) / 2, th.img.w, th.img.h);
        img->data = nullptr;
        XDestroyImage(img);
        return true;
    };
    auto paint = [&] {
        Tab& tb = tabs[(size_t)cur];
        hits.clear();
        const Pixmap buf = XCreatePixmap(d, win, (unsigned)W, (unsigned)H, (unsigned)DefaultDepth(d, DefaultScreen(d)));
        // Com vidro a janela é toda vidro: separadores e barra lateral não têm fundo próprio.
        const bool glassy = glass.paint(d, buf, gc, W, H);
        if (!glassy) {
            XSetForeground(d, gc, col(t.surface));
            XFillRectangle(d, buf, gc, 0, 0, (unsigned)W, (unsigned)H);
            XSetForeground(d, gc, col(t.bg));
            XFillRectangle(d, buf, gc, 0, 0, (unsigned)W, (unsigned)tabH);
        }
        int x = s2;
        for (int i = 0; i < (int)tabs.size(); ++i) {
            std::string name = tabs[(size_t)i].path == "/" ? "/" : tabs[(size_t)i].path.substr(tabs[(size_t)i].path.find_last_of('/') + 1);
            if (tabs[(size_t)i].path == home) name = "Pasta pessoal";
            const int tw = std::min(200, nigor_text::width(d, small, name) + 2 * s3 + 14);
            if (i == cur) ember::rounded(d, buf, gc, x, s1, tw, tabH - s1, r1, col(glassy ? t.raised : t.surface));
            XSetForeground(d, gc, col(i == cur ? t.text : t.textDim));
            nigor_text::draw(d, buf, gc, small, x + s3, nigor_text::baseline(0, tabH, small) + s1 / 2,
                             nigor_text::fit(d, small, name, tw - 2 * s3 - 14));
            if (tabs.size() > 1) {   // ×
                const int cx = x + tw - s2 - 8, cy = tabH / 2 - 3;
                XDrawLine(d, buf, gc, cx, cy, cx + 6, cy + 6);
                XDrawLine(d, buf, gc, cx + 6, cy, cx, cy + 6);
                hits.push_back({cx - 4, 0, 14, tabH, 1, i});
            }
            hits.push_back({x, 0, tw, tabH, 0, i});
            x += tw + s1;
        }
        XSetForeground(d, gc, col(glass.dim(t.textDim)));   // + novo separador
        XDrawLine(d, buf, gc, x + s2, tabH / 2, x + s2 + 10, tabH / 2);
        XDrawLine(d, buf, gc, x + s2 + 5, tabH / 2 - 5, x + s2 + 5, tabH / 2 + 5);
        hits.push_back({x, 0, 26, tabH, 2, 0});

        // ferramentas: ← → ↑ e o caminho
        const int ty = tabH + s2, bh = toolH - 2 * s2;
        // Setas desenhadas (as fontes do sistema nem sempre têm ← → ↑). dir: 0 esq., 1 dir., 2 cima.
        auto button = [&](int bx, int kind, bool enabled, int dir) {
            ember::rounded(d, buf, gc, bx, ty, bh, bh, r1, col(t.raised));
            XSetForeground(d, gc, col(enabled ? t.text : t.outline));
            XSetLineAttributes(d, gc, 2, LineSolid, CapRound, JoinRound);
            const int cx = bx + bh / 2, cy = ty + bh / 2, k = std::max(4, bh / 5);
            if (dir == 2) { XDrawLine(d, buf, gc, cx, cy - k, cx, cy + k); XDrawLine(d, buf, gc, cx - k, cy, cx, cy - k); XDrawLine(d, buf, gc, cx + k, cy, cx, cy - k); }
            else {
                const int sgn = dir == 0 ? -1 : 1;
                XDrawLine(d, buf, gc, cx - k, cy, cx + k, cy);
                XDrawLine(d, buf, gc, cx + sgn * k, cy, cx, cy - k);
                XDrawLine(d, buf, gc, cx + sgn * k, cy, cx, cy + k);
            }
            XSetLineAttributes(d, gc, 0, LineSolid, CapButt, JoinMiter);
            hits.push_back({bx, ty, bh, bh, kind, 0});
        };
        button(s3, 3, !tb.back.empty(), 0);
        button(s3 + bh + s1, 4, !tb.fwd.empty(), 1);
        button(s3 + 2 * (bh + s1), 5, tb.path != "/", 2);
        {   // grelha ou lista (à direita)
            const int vx = W - s3 - bh;
            ember::rounded(d, buf, gc, vx, ty, bh, bh, r1, col(t.raised));
            XSetForeground(d, gc, col(t.text));
            const int q = std::max(3, bh / 5), cx = vx + bh / 2, cy = ty + bh / 2;
            if (grid) for (int k = 0; k < 4; ++k)   // mostra para onde muda: lista
                XFillRectangle(d, buf, gc, cx - q - 1, cy - q - 1 + k * (q * 2 / 3 + 1), (unsigned)(2 * q + 2), 2);
            else for (int k = 0; k < 4; ++k)
                XFillRectangle(d, buf, gc, cx - q - 1 + (k % 2) * (q + 2), cy - q - 1 + (k / 2) * (q + 2), (unsigned)q, (unsigned)q);
            hits.push_back({vx, ty, bh, bh, 16, 0});
        }
        const int fx = s3 + 3 * (bh + s1) + s2, fw = W - fx - s3 - bh - s2;
        ember::rounded(d, buf, gc, fx, ty, fw, bh, r1, col(t.sunken));
        XSetForeground(d, gc, col(t.text));
        std::string where = shortPath(tb.path, home);
        if (!tb.filter.empty()) where += "   •   filtro: " + tb.filter;
        nigor_text::draw(d, buf, gc, body, fx + s3, nigor_text::baseline(ty, bh, body), nigor_text::fit(d, body, where, fw - 2 * s3));
        if (!tb.filter.empty()) {
            XSetForeground(d, gc, col(t.accent));
            XFillRectangle(d, buf, gc, fx + s2, ty + bh - 2, (unsigned)(fw - 2 * s2), 2);
        }

        // barra lateral
        const int sy0 = tabH + toolH;
        if (!glassy) {
            XSetForeground(d, gc, col(t.bg));
            XFillRectangle(d, buf, gc, 0, sy0, (unsigned)sideW, (unsigned)(H - sy0));
        } else {
            XSetForeground(d, gc, col(t.outline));
            XDrawLine(d, buf, gc, sideW - 1, sy0 + s2, sideW - 1, H - s2);
        }
        XSetForeground(d, gc, col(glass.dim(t.textDim)));
        nigor_text::draw(d, buf, gc, small, s3 + s1, sy0 + s2 + small.ascent + s1, "LOCAIS");
        const int placesTop = sy0 + s2 + small.height() + s3;
        for (int i = 0; i < (int)places.size(); ++i) {
            const int y = placesTop + i * rowH;
            const bool here = tb.path == places[(size_t)i].path;
            if (drag.active && drag.target == places[(size_t)i].path) ember::rounded(d, buf, gc, s2, y, sideW - 2 * s2, rowH, r1, col(t.accentFill));
            if (here) {
                ember::rounded(d, buf, gc, s2, y, sideW - 2 * s2, rowH, r1, col(t.raised));
                XSetForeground(d, gc, col(t.accent));
                XFillRectangle(d, buf, gc, s2, y + s2, 3, (unsigned)(rowH - 2 * s2));
            }
            const bool trash = places[(size_t)i].label == std::string("Lixo");
            if (!nigor_icon::paintRedVelvetIcon(d, buf, trash ? "nigor-trash" : "nigor-folder", 16,
                                                s3 + s1, y + (rowH - 16) / 2))
                ember::icon(d, buf, gc, trash ? 6 : 2, s3 + s1, y + (rowH - 16) / 2, col(here ? t.accent : t.textDim));
            XSetForeground(d, gc, col(here ? t.text : t.textDim));
            nigor_text::draw(d, buf, gc, body, s3 + s1 + 16 + s2, nigor_text::baseline(y, rowH, body), places[(size_t)i].label);
            hits.push_back({0, y, sideW, rowH, 6, i});
        }
        {   // espaço livre no disco da pasta pessoal, com uma barra
            struct statvfs fs{};
            if (statvfs(home.c_str(), &fs) == 0 && fs.f_blocks) {
                const long long total = (long long)fs.f_blocks * fs.f_frsize, avail = (long long)fs.f_bavail * fs.f_frsize;
                const int dy = placesTop + (int)places.size() * rowH + s4;
                if (dy + small.height() + s3 < H - s3) {
                    XSetForeground(d, gc, col(glass.dim(t.textDim)));
                    nigor_text::draw(d, buf, gc, small, s3 + s1, dy + small.ascent,
                                     nigor_text::fit(d, small, humanSize(avail) + " livres de " + humanSize(total), sideW - 2 * s3));
                    const int bw = sideW - 2 * s3 - s1;
                    ember::rounded(d, buf, gc, s3 + s1, dy + small.height() + s2, bw, 6, 3, col(t.sunken));
                    ember::rounded(d, buf, gc, s3 + s1, dy + small.height() + s2, std::max(6, (int)(bw * (1.0 - (double)avail / total))), 6, 3, col(t.accent));
                }
            }
        }

        // cabeçalho e lista
        const int pvW = previewW();
        const int lx = sideW, lw = W - sideW - pvW, dateW = nigor_text::width(d, small, "00/00/0000 00:00") + 2 * s3,
                  sizeW = nigor_text::width(d, small, "000,0 MB") + 2 * s3;
        const int hy = sy0;
        const int lr = lx + lw;   // fim da lista (antes da pré-visualização)
        if (grid) {   // título da pasta e contagem, como na referência
            std::string title = tb.path == home ? "Pasta pessoal" : tb.path == "/" ? "/" : tb.path.substr(tb.path.find_last_of('/') + 1);
            XSetForeground(d, gc, col(t.text));
            nigor_text::draw(d, buf, gc, bold, lx + s3, nigor_text::baseline(hy, rowH, bold), nigor_text::fit(d, bold, title, lw / 2));
            std::string count = std::to_string(tb.shown.size()) + (tb.shown.size() == 1 ? " item" : " itens");
            const size_t chosen = tb.picked.empty() ? (tb.shown.empty() ? 0 : 1) : tb.picked.size();
            if (chosen) count += " · " + std::to_string(chosen) + (chosen == 1 ? " selecionado" : " selecionados");
            XSetForeground(d, gc, col(glass.dim(t.textDim)));
            nigor_text::draw(d, buf, gc, small, lr - s3 - nigor_text::width(d, small, count), nigor_text::baseline(hy, rowH, small), count);
        } else {
            XSetForeground(d, gc, col(glass.dim(t.textDim)));
            nigor_text::draw(d, buf, gc, small, lx + s3 + 16 + s2, nigor_text::baseline(hy, rowH, small), "Nome");
            nigor_text::draw(d, buf, gc, small, lr - dateW - sizeW, nigor_text::baseline(hy, rowH, small), "Tamanho");
            nigor_text::draw(d, buf, gc, small, lr - dateW, nigor_text::baseline(hy, rowH, small), "Modificado");
            XSetForeground(d, gc, col(t.outline));
            XDrawLine(d, buf, gc, lx + s2, hy + rowH - 1, lr - s2, hy + rowH - 1);
        }
        ensureVisible(tb);
        const int vr = visibleRows();
        // O vazio da lista também responde (clique direito: menu da pasta; clique: limpa a seleção).
        hits.push_back({lx, listTop(), lw, grid ? gridRows() * tileH : vr * rowH, 9, 0});
        if (!tb.ok || tb.shown.empty()) {
            XSetForeground(d, gc, col(glass.dim(t.textDim)));
            const char* msg = !tb.ok ? "Sem acesso a esta pasta" : !tb.filter.empty() ? "Nada corresponde ao filtro" : "Pasta vazia";
            nigor_text::draw(d, buf, gc, body, lx + s4, listTop() + s4 + body.ascent, msg);
        }
        const int nameX = lx + s3 + 16 + s2, nameW = lw - dateW - sizeW - 16 - 3 * s3;
        std::vector<Hit> rows;
        if (grid) {   // grelha: ícone grande (ou a miniatura do PNG), nome e tamanho por baixo
            const int cols = gridCols(), x0 = lx + s3 + (lw - 2 * s3 - cols * tileW) / 2;
            for (int k = 0; k < vr && tb.scroll + k < (int)tb.shown.size(); ++k) {
                const int i = tb.scroll + k, tx = x0 + (k % cols) * tileW, ty2 = listTop() + (k / cols) * tileH;
                const Entry& e = tb.shown[(size_t)i];
                const bool on = isPicked(tb, i);
                if (drag.active && e.dir && drag.target == join(tb.path, e.name))
                    ember::rounded(d, buf, gc, tx + s1, ty2, tileW - 2 * s1, tileH - s1, r2, col(t.accentFill));
                else if (on) {
                    ember::rounded(d, buf, gc, tx + s1, ty2, tileW - 2 * s1, tileH - s1, r2, col(t.accent));
                    ember::rounded(d, buf, gc, tx + s1 + 1, ty2 + 1, tileW - 2 * s1 - 2, tileH - s1 - 2, r2 - 1, col(t.raised));
                }
                const int ix = tx + (tileW - tileIcon) / 2, iy = ty2 + s3;
                if (!paintThumb(buf, join(tb.path, e.name), e, ix, iy, tileIcon) &&
                    !nigor_icon::paintRedVelvetIcon(d, buf, e.dir ? "nigor-folder" : "nigor-document", tileIcon, ix, iy))
                    ember::icon(d, buf, gc, e.dir ? 2 : 3, ix + tileIcon / 2 - 8, iy + tileIcon / 2 - 8, col(t.textDim));
                const bool cut = clipCut && std::find(clip.begin(), clip.end(), join(tb.path, e.name)) != clip.end();
                const int ny = iy + tileIcon + s2;
                const std::string shown = ren.on && e.name == ren.from ? ren.text : e.name;
                const std::string label = nigor_text::fit(d, body, shown, tileW - 2 * s2);
                const int lw2 = nigor_text::width(d, body, label);
                if (ren.on && e.name == ren.from) {   // mudar o nome: o campo fica no sítio do nome
                    ember::rounded(d, buf, gc, tx + s1, ny - 1, tileW - 2 * s1, body.height() + 2, r1, col(t.sunken));
                    XSetForeground(d, gc, col(t.accent));
                    XFillRectangle(d, buf, gc, tx + (tileW + lw2) / 2 + 1, ny, 1, (unsigned)body.height());
                }
                XSetForeground(d, gc, col(cut ? t.textDim : t.text));
                nigor_text::draw(d, buf, gc, body, tx + (tileW - lw2) / 2, ny + body.ascent, label);
                const std::string sub = e.dir ? "pasta" : humanSize(e.size);
                XSetForeground(d, gc, col(glass.dim(t.textDim)));
                nigor_text::draw(d, buf, gc, small, tx + (tileW - nigor_text::width(d, small, sub)) / 2, ny + body.height() + small.ascent, sub);
                rows.push_back({tx, ty2, tileW, tileH, 7, i});
            }
        }
        for (int r = 0; !grid && r < vr && tb.scroll + r < (int)tb.shown.size(); ++r) {
            const int i = tb.scroll + r, y = listTop() + r * rowH;
            const Entry& e = tb.shown[(size_t)i];
            if (isPicked(tb, i)) ember::rounded(d, buf, gc, lx + s1, y, lw - 2 * s1, rowH, r1, col(t.raised));
            if (drag.active && e.dir && drag.target == join(tb.path, e.name)) {   // pasta onde vai largar
                ember::rounded(d, buf, gc, lx + s1, y, lw - 2 * s1, rowH, r1, col(t.accentFill));
            }
            if (i == tb.sel) {
                XSetForeground(d, gc, col(t.accent));
                XFillRectangle(d, buf, gc, lx + s1, y + s2, 3, (unsigned)(rowH - 2 * s2));
            }
            const bool cut = clipCut && std::find(clip.begin(), clip.end(), join(tb.path, e.name)) != clip.end();
            if (!nigor_icon::paintRedVelvetIcon(d, buf, e.dir ? "nigor-folder" : "nigor-document", 16,
                                                lx + s3, y + (rowH - 16) / 2))
                ember::icon(d, buf, gc, e.dir ? 2 : 3, lx + s3, y + (rowH - 16) / 2, col(e.dir ? t.accent : t.textDim));
            if (ren.on && e.name == ren.from) {   // mudar o nome: campo de texto no sítio do nome
                ember::rounded(d, buf, gc, nameX - s1, y + 2, nameW, rowH - 4, r1, col(t.sunken));
                XSetForeground(d, gc, col(t.accent));
                XFillRectangle(d, buf, gc, nameX - s1 + s1, y + rowH - 4, (unsigned)(nameW - 2 * s1), 2);
                // Corta à esquerda só se o cursor deixaria de se ver.
                size_t off = 0;
                while (off < ren.caret && nigor_text::width(d, body, ren.text.substr(off, ren.caret - off)) > nameW - 3 * s2)
                    off += nigor_text::step(ren.text, off);
                const std::string vis = ren.text.substr(off);
                const int tx = nameX + s1, base = nigor_text::baseline(y, rowH, body);
                if (ren.pick > off) {   // o que está escolhido, como no Windows
                    const int pw = nigor_text::width(d, body, ren.text.substr(off, ren.pick - off));
                    ember::rounded(d, buf, gc, tx - 1, y + s1, std::min(pw + 2, nameW - 2 * s1), rowH - 2 * s1, 0, col(t.accentFill));
                }
                XSetForeground(d, gc, col(t.text));
                nigor_text::draw(d, buf, gc, body, tx, base, nigor_text::fit(d, body, vis, nameW - 2 * s2));
                const int cx = tx + nigor_text::width(d, body, ren.text.substr(off, ren.caret - off));
                XFillRectangle(d, buf, gc, std::min(cx, nameX + nameW - s2), y + s1 + 1, 1, (unsigned)(rowH - 2 * s1 - 2));
            } else {
                XSetForeground(d, gc, col(cut ? t.textDim : t.text));
                nigor_text::draw(d, buf, gc, body, nameX, nigor_text::baseline(y, rowH, body), nigor_text::fit(d, body, e.name, nameW));
            }
            XSetForeground(d, gc, col(glass.dim(t.textDim)));
            if (!e.dir) nigor_text::draw(d, buf, gc, small, lr - dateW - sizeW, nigor_text::baseline(y, rowH, small), humanSize(e.size));
            char when[32] = "";
            if (e.mtime) std::strftime(when, sizeof when, "%d/%m/%Y %H:%M", std::localtime(&e.mtime));
            nigor_text::draw(d, buf, gc, small, lr - dateW, nigor_text::baseline(y, rowH, small), when);
            rows.push_back({lx, y, lw, rowH, 7, i});
        }
        hits.insert(hits.begin(), rows.begin(), rows.end());   // as linhas ganham ao vazio
        if (pvW && !tb.shown.empty() && tb.sel >= 0 && tb.sel < (int)tb.shown.size()) {   // pré-visualização
            const Entry& e = tb.shown[(size_t)tb.sel];
            const int px0 = W - pvW, fy0 = H - small.height() - 2 * s2;
            ember::rounded(d, buf, gc, px0, sy0, pvW, fy0 - sy0, 0, col(t.raised));
            XSetForeground(d, gc, col(t.outline));
            XDrawLine(d, buf, gc, px0, sy0, px0, fy0);
            const int bw = pvW - 2 * s4, bh2 = bw * 9 / 16, bx = px0 + s4, by = sy0 + s4;
            ember::rounded(d, buf, gc, bx, by, bw, bh2, r2, col(t.surface));
            const std::string full = join(tb.path, e.name);
            int iw = 0, ih = 0;
            if (!paintThumb(buf, full, e, bx + (bw - std::min(bw, bh2)) / 2, by, std::min(bw, bh2), &iw, &ih))
                nigor_icon::paintRedVelvetIcon(d, buf, e.dir ? "nigor-folder" : "nigor-document", 128, bx + (bw - 128) / 2, by + (bh2 - 128) / 2);
            int y = by + bh2 + s4;
            XSetForeground(d, gc, col(t.text));
            nigor_text::draw(d, buf, gc, bold, bx, y + bold.ascent, nigor_text::fit(d, bold, e.name, bw));
            y += bold.height() + s3;
            std::vector<std::pair<std::string, std::string>> rows2 = {{"Tipo", e.dir ? "Pasta" : kindOf(e.name)}};
            if (iw) rows2.push_back({"Dimensões", std::to_string(iw) + " × " + std::to_string(ih)});
            if (!e.dir) rows2.push_back({"Tamanho", humanSize(e.size)});
            char when[32] = "";
            if (e.mtime) std::strftime(when, sizeof when, "%d/%m/%Y %H:%M", std::localtime(&e.mtime));
            rows2.push_back({"Modificado", when});
            rows2.push_back({"Local", shortPath(tb.path, home)});
            for (const auto& [k, v] : rows2) {
                if (y + rowH > fy0 - s2) break;
                XSetForeground(d, gc, col(glass.dim(t.textDim)));
                nigor_text::draw(d, buf, gc, small, bx, nigor_text::baseline(y, rowH, small), k);
                XSetForeground(d, gc, col(t.text));
                const std::string vv = nigor_text::fit(d, small, v, bw * 2 / 3);
                nigor_text::draw(d, buf, gc, small, bx + bw - nigor_text::width(d, small, vv), nigor_text::baseline(y, rowH, small), vv);
                XSetForeground(d, gc, col(t.outline));
                XDrawLine(d, buf, gc, bx, y + rowH - 1, bx + bw, y + rowH - 1);
                y += rowH;
            }
        }
        // rodapé
        const int fy = H - small.height() - 2 * s2;
        XSetForeground(d, gc, col(t.outline));
        XDrawLine(d, buf, gc, lx, fy, W, fy);
        XSetForeground(d, gc, col(glass.dim(t.textDim)));
        std::string foot = std::to_string(tb.shown.size()) + (tb.shown.size() == 1 ? " item" : " itens");
        if (tb.picked.size() > 1) foot += " · " + std::to_string(tb.picked.size()) + " selecionados";
        if (hidden) foot += " · ocultos visíveis";
        if (!clip.empty()) foot += " · " + std::to_string(clip.size()) + (clipCut ? " para mover" : " para copiar");
        if (!status.empty()) foot += " · " + status;
        int footW = lw - 2 * s3;
        if (busy > 0) {   // barra de progresso e «Cancelar» à direita do rodapé
            const char* cancel = "Cancelar";
            const int cw = nigor_text::width(d, small, cancel) + 2 * s3, ch2 = small.height() + s1;
            const int cx = W - s3 - cw, cy = fy + (H - fy - ch2) / 2;
            ember::rounded(d, buf, gc, cx, cy, cw, ch2, r1, col(t.raised));
            XSetForeground(d, gc, col(t.text));
            nigor_text::draw(d, buf, gc, small, cx + s3, nigor_text::baseline(cy, ch2, small), cancel);
            hits.insert(hits.begin(), Hit{cx, cy, cw, ch2, 15, 0});
            const int bw = std::min(220, lw / 3), bx = cx - s3 - bw, by = fy + (H - fy) / 2 - 3;
            ember::rounded(d, buf, gc, bx, by, bw, 6, 3, col(t.sunken));
            const double fr = progressOf(job.done, job.total);
            if (fr >= 0) {
                if (fr > 0) ember::rounded(d, buf, gc, bx, by, std::max(6, (int)(bw * fr)), 6, 3, col(t.accent));
            } else {   // sem total conhecido: um segmento que vai e vem
                const double ph = std::chrono::duration<double>(std::chrono::steady_clock::now() - job.started).count();
                const int seg = bw / 4, pos = (int)((0.5 + 0.5 * std::sin(ph * 3.0)) * (bw - seg));
                ember::rounded(d, buf, gc, bx + pos, by, seg, 6, 3, col(t.accent));
            }
            if (fr >= 0) foot += " " + std::to_string((int)(fr * 100)) + "% · " + humanSize(job.done) + " de " + humanSize(job.total);
            footW = bx - s3 - (lx + s3);
        }
        nigor_text::draw(d, buf, gc, small, lx + s3, fy + s2 + small.ascent, nigor_text::fit(d, small, foot, footW));
        // Arrastar: o que vai acontecer, junto ao ponteiro.
        if (drag.active) {
            const auto n = pickedNames(tb).size();
            const std::string what = std::string(drag.copy ? "Copiar " : "Mover ") + (n == 1 ? "1 item" : std::to_string(n) + " itens") +
                                     (drag.target.empty() ? "" : " para «" + drag.targetLabel + "»");
            const int tw = nigor_text::width(d, small, what) + 2 * s3, th = small.height() + 2 * s1;
            const int tx = std::min(drag.x + 16, W - tw - 2), ty2 = std::min(drag.y + 18, H - th - 2);
            ember::rounded(d, buf, gc, tx, ty2, tw, th, r1, col(drag.target.empty() ? t.raised : t.accentFill));
            XSetForeground(d, gc, col(t.text));
            nigor_text::draw(d, buf, gc, small, tx + s3, nigor_text::baseline(ty2, th, small), what);
        }

        // Menu do clique direito, por cima de tudo (como no Windows: atalhos à direita, separadores).
        if (menu.open) {
            int mw = 0;
            for (const auto& it : menu.items)
                mw = std::max(mw, nigor_text::width(d, body, it.label) + nigor_text::width(d, small, it.keys) + 5 * s3);
            mw = std::max(mw, 220);
            const int ih = body.height() + 2 * s2, sep = s2;
            int mh = 2 * s1;
            for (const auto& it : menu.items) mh += ih + (it.sepBefore ? sep : 0);
            menu.x = std::clamp(menu.x, 0, std::max(0, W - mw - 2));
            menu.y = std::clamp(menu.y, 0, std::max(0, H - mh - 2));
            ember::rounded(d, buf, gc, menu.x + 2, menu.y + 3, mw, mh, r2, col(t.bg));   // sombra
            ember::rounded(d, buf, gc, menu.x, menu.y, mw, mh, r2, col(t.outline));
            ember::rounded(d, buf, gc, menu.x + 1, menu.y + 1, mw - 2, mh - 2, r2 - 1, col(t.raised));
            int y = menu.y + s1;
            for (int i = 0; i < (int)menu.items.size(); ++i) {
                const MenuItem& it = menu.items[(size_t)i];
                if (it.sepBefore) {
                    XSetForeground(d, gc, col(t.outline));
                    XDrawLine(d, buf, gc, menu.x + s3, y + sep / 2, menu.x + mw - s3, y + sep / 2);
                    y += sep;
                }
                if (i == menu.hover && it.enabled) {
                    ember::rounded(d, buf, gc, menu.x + s1, y, mw - 2 * s1, ih, r1, col(t.accentFill));
                }
                XSetForeground(d, gc, col(it.enabled ? t.text : t.textDim));
                nigor_text::draw(d, buf, gc, body, menu.x + s3, nigor_text::baseline(y, ih, body), it.label);
                if (!it.keys.empty()) {
                    XSetForeground(d, gc, col(t.textDim));
                    nigor_text::draw(d, buf, gc, small, menu.x + mw - s3 - nigor_text::width(d, small, it.keys),
                                     nigor_text::baseline(y, ih, small), it.keys);
                }
                hits.insert(hits.begin(), Hit{menu.x, y, mw, ih, 8, i});
                y += ih;
            }
        }
        // «Abrir com…»: cartão ao centro com a lista de aplicações.
        if (ow.on) {
            const int cw = std::min(480, W - 40), ih = body.height() + 2 * s2, headH2 = small.height() + s2;
            const int ch2 = std::min(H - 40, 560), x0 = (W - cw) / 2, y0 = (H - ch2) / 2;
            ember::rounded(d, buf, gc, x0 + 3, y0 + 4, cw, ch2, r2, col(t.bg));
            ember::rounded(d, buf, gc, x0, y0, cw, ch2, r2, col(t.outline));
            ember::rounded(d, buf, gc, x0 + 1, y0 + 1, cw - 2, ch2 - 2, r2 - 1, col(t.surface));
            hits.insert(hits.begin(), Hit{x0, y0, cw, ch2, 14, 0});
            XSetForeground(d, gc, col(t.text));
            const std::string fname = ow.file.substr(ow.file.find_last_of('/') + 1);
            nigor_text::draw(d, buf, gc, bold, x0 + s4, y0 + s4 + bold.ascent, nigor_text::fit(d, bold, "Abrir «" + fname + "» com", cw - 2 * s4));
            XSetForeground(d, gc, col(t.textDim));
            nigor_text::draw(d, buf, gc, small, x0 + s4, y0 + s4 + bold.height() + s1 + small.ascent, ow.mime.empty() ? "tipo desconhecido" : ow.mime);
            const int listY = y0 + s4 + bold.height() + s1 + small.height() + s3;
            const int footY = y0 + ch2 - s4 - (body.height() + 2 * s2);
            const int checkY = footY - s2 - ih;
            // Linhas: cabeçalhos de secção e aplicações, com deslocamento.
            struct Line { int kind; int idx; std::string text; };   // 0 cabeçalho, 1 aplicação
            std::vector<Line> lines;
            if (!ow.rec.empty()) lines.push_back({0, -1, "Recomendadas"});
            for (int i = 0; i < (int)ow.rec.size(); ++i) lines.push_back({1, i, ow.rec[(size_t)i].name});
            if (!ow.other.empty()) lines.push_back({0, -1, "Outras aplicações"});
            for (int i = 0; i < (int)ow.other.size(); ++i) lines.push_back({1, (int)ow.rec.size() + i, ow.other[(size_t)i].name});
            int y = listY;
            const int maxY = checkY - s2;
            int total = 0;
            for (const auto& l : lines) total += l.kind ? ih : headH2;
            ow.scroll = std::clamp(ow.scroll, 0, std::max(0, total - (maxY - listY)));
            int skip = ow.scroll;
            for (const auto& l : lines) {
                const int lh = l.kind ? ih : headH2;
                if (skip >= lh) { skip -= lh; continue; }
                if (y + lh > maxY) break;
                if (l.kind == 0) {
                    XSetForeground(d, gc, col(t.textDim));
                    nigor_text::draw(d, buf, gc, small, x0 + s4, y + small.ascent + s1 / 2, l.text);
                } else {
                    if (l.idx == ow.hover) ember::rounded(d, buf, gc, x0 + s2, y, cw - 2 * s2, ih, r1, col(t.raised));
                    ember::icon(d, buf, gc, 6, x0 + s4, y + (ih - 16) / 2, col(l.idx == 0 && !ow.rec.empty() ? t.accent : t.textDim));
                    XSetForeground(d, gc, col(t.text));
                    std::string label = l.text;
                    if (l.idx == 0 && !ow.rec.empty()) label += "  (predefinida)";
                    nigor_text::draw(d, buf, gc, body, x0 + s4 + 16 + s3, nigor_text::baseline(y, ih, body), nigor_text::fit(d, body, label, cw - 2 * s4 - 16 - s3));
                    hits.insert(hits.begin(), Hit{x0 + s2, y, cw - 2 * s2, ih, 11, l.idx});
                }
                y += lh;
            }
            // «Usar sempre», como no Windows.
            const int bx = x0 + s4, box = 16, by = checkY + (ih - box) / 2;
            ember::rounded(d, buf, gc, bx, by, box, box, 3, col(ow.always ? t.accentFill : t.sunken));
            if (ow.always) {
                XSetForeground(d, gc, col(t.text));
                XSetLineAttributes(d, gc, 2, LineSolid, CapRound, JoinRound);
                XDrawLine(d, buf, gc, bx + 3, by + 8, bx + 7, by + 12);
                XDrawLine(d, buf, gc, bx + 7, by + 12, bx + 13, by + 4);
                XSetLineAttributes(d, gc, 0, LineSolid, CapButt, JoinMiter);
            }
            XSetForeground(d, gc, col(t.text));
            nigor_text::draw(d, buf, gc, body, bx + box + s2, nigor_text::baseline(checkY, ih, body),
                             nigor_text::fit(d, body, "Usar sempre esta aplicação para este tipo", cw - 2 * s4 - box - s2));
            hits.insert(hits.begin(), Hit{x0 + s2, checkY, cw - 2 * s2, ih, 12, 0});
            const char* cancel = "Cancelar";
            const int bw = nigor_text::width(d, body, cancel) + 2 * s4, bh2 = body.height() + 2 * s2;
            ember::rounded(d, buf, gc, x0 + cw - s4 - bw, footY, bw, bh2, r1, col(t.raised));
            XSetForeground(d, gc, col(t.text));
            nigor_text::draw(d, buf, gc, body, x0 + cw - s4 - bw + s4, nigor_text::baseline(footY, bh2, body), cancel);
            hits.insert(hits.begin(), Hit{x0 + cw - s4 - bw, footY, bw, bh2, 13, 0});
        }
        // Propriedades: cartão ao centro.
        if (props.on) {
            int kw = 0, vw = 0;
            for (const auto& [k, v] : props.rows) {
                kw = std::max(kw, nigor_text::width(d, small, k));
                vw = std::max(vw, nigor_text::width(d, body, v));
            }
            const int pw = std::clamp(kw + vw + 4 * s4, 340, W - 40), lh = body.height() + s2;
            const int ph = s4 + bold.height() + s4 + (int)props.rows.size() * lh + s4 + body.height() + 2 * s2 + s4;
            const int x0 = (W - pw) / 2, y0 = (H - ph) / 2;
            ember::rounded(d, buf, gc, x0 + 3, y0 + 4, pw, ph, r2, col(t.bg));
            ember::rounded(d, buf, gc, x0, y0, pw, ph, r2, col(t.outline));
            ember::rounded(d, buf, gc, x0 + 1, y0 + 1, pw - 2, ph - 2, r2 - 1, col(t.surface));
            XSetForeground(d, gc, col(t.text));
            nigor_text::draw(d, buf, gc, bold, x0 + s4, y0 + s4 + bold.ascent, nigor_text::fit(d, bold, props.title, pw - 2 * s4));
            int y = y0 + s4 + bold.height() + s4;
            for (const auto& [k, v] : props.rows) {
                XSetForeground(d, gc, col(t.textDim));
                nigor_text::draw(d, buf, gc, small, x0 + s4, nigor_text::baseline(y, lh, small), k);
                XSetForeground(d, gc, col(t.text));
                nigor_text::draw(d, buf, gc, body, x0 + s4 + kw + s4, nigor_text::baseline(y, lh, body),
                                 nigor_text::fit(d, body, v, pw - kw - 3 * s4));
                y += lh;
            }
            const char* ok = "Fechar";
            const int bw = nigor_text::width(d, body, ok) + 2 * s4, bh2 = body.height() + 2 * s2;
            const int bx = x0 + pw - s4 - bw, by = y0 + ph - s4 - bh2;
            ember::rounded(d, buf, gc, bx, by, bw, bh2, r1, col(t.accentFill));
            XSetForeground(d, gc, col(t.text));
            nigor_text::draw(d, buf, gc, body, bx + s4, nigor_text::baseline(by, bh2, body), ok);
            hits.insert(hits.begin(), Hit{0, 0, W, H, 10, 0});   // qualquer clique fecha
        }
        XCopyArea(d, buf, win, gc, 0, 0, (unsigned)W, (unsigned)H, 0, 0);
        XFreePixmap(d, buf);
    };

    auto openEntry = [&](Tab& tb, int i) {
        if (i < 0 || i >= (int)tb.shown.size()) return;
        const Entry& e = tb.shown[(size_t)i];
        const std::string p = join(tb.path, e.name);
        if (e.dir) go(tb, p);
        else { spawn({"xdg-open", p}); status = "a abrir " + e.name; }
    };
    // Operações longas (copiar, mover, extrair, comprimir) em segundo plano, uma de cada vez;
    // a lista recarrega quando acabam.
    // Uma operação pode ter vários comandos (um por item): correm por ordem num processo filho;
    // o primeiro que falhar pára o resto. Cancelar mata o grupo inteiro.
    auto startJobs = [&](const std::vector<std::vector<std::string>>& cmds, const std::string& doing, const std::string& done,
                         long long total = -1, const std::vector<std::string>& dests = {}) {
        if (busy) { status = "espere: ainda está a decorrer outra operação"; return false; }
        signal(SIGCHLD, SIG_DFL);
        busy = fork();
        if (busy == 0) {
            setpgid(0, 0);
            const int null = open("/dev/null", O_RDWR);
            if (null >= 0) { dup2(null, 0); dup2(null, 1); dup2(null, 2); }
            for (const auto& args : cmds) {
                const pid_t c = fork();
                if (c == 0) {
                    std::vector<char*> av;
                    for (const auto& a : args) av.push_back(const_cast<char*>(a.c_str()));
                    av.push_back(nullptr);
                    execvp(av[0], av.data());
                    _exit(127);
                }
                int st = 0;
                if (c < 0 || waitpid(c, &st, 0) != c || !WIFEXITED(st) || WEXITSTATUS(st) != 0) _exit(1);
            }
            _exit(0);
        }
        if (busy < 0) { busy = 0; signal(SIGCHLD, SIG_IGN); status = "não foi possível iniciar"; return false; }
        setpgid(busy, busy);
        status = doing;
        busyDone = done;
        job = {};
        job.total = total;
        job.dests = dests;
        job.started = job.measured = std::chrono::steady_clock::now();
        return true;
    };
    auto startJob = [&](const std::vector<std::string>& args, const std::string& doing, const std::string& done,
                        long long total = -1, const std::vector<std::string>& dests = {}) {
        return startJobs({args}, doing, done, total, dests);
    };
    // Desfazer (Ctrl+Z): a última operação, guardada como pares (de, para) a repor ao contrário.
    struct Undo { enum Kind { Nothing, Rename, Move, Created, Trashed } kind = Nothing; std::vector<std::pair<std::string, std::string>> pairs; } undo;
    // Mover ou copiar caminhos para uma pasta (colar e largar), com progresso nas cópias.
    auto transfer = [&](const std::vector<std::string>& from, const std::string& to, bool move) {
        for (const auto& p : from)
            if (to == p || to.compare(0, p.size() + 1, p + "/") == 0) { status = "não se pode pôr uma pasta dentro dela própria"; return false; }
        // O que já existe no destino nunca é substituído: o novo leva «- Cópia» (como no Windows).
        bool ok = false;
        std::vector<std::string> taken;
        for (const auto& e : listDir(to, true, ok)) taken.push_back(e.name);
        std::vector<std::vector<std::string>> cmds;
        std::vector<std::string> dests;
        std::vector<std::pair<std::string, std::string>> pairs;
        long long total = 0;
        int renamed = 0;
        for (const auto& p : from) {
            const std::string base = p.substr(p.find_last_of('/') + 1);
            if (move && parentOf(p) == to) continue;   // mover para a mesma pasta: nada a fazer
            struct stat st{};
            const bool isDir = lstat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
            const std::string nm = copyName(base, isDir, taken);
            renamed += nm != base;
            taken.push_back(nm);
            const std::string dst = join(to, nm);
            cmds.push_back(move ? std::vector<std::string>{"mv", "-n", "-T", "--", p, dst}
                                : std::vector<std::string>{"cp", "-r", "-n", "-T", "--", p, dst});
            dests.push_back(dst);
            pairs.push_back({p, dst});
            if (!move) total += treeSize(p);
        }
        if (cmds.empty()) { status = "já está nesta pasta"; return false; }
        const std::string note = renamed ? " (" + std::to_string(renamed) + (renamed == 1 ? " com nome «- Cópia»)" : " com nomes «- Cópia»)") : "";
        // Mover dentro do mesmo disco é instantâneo: sem percentagem.
        if (!startJobs(cmds, move ? "a mover..." : "a copiar...", (move ? "movido" : "copiado") + note, move ? -1 : total,
                       move ? std::vector<std::string>{} : dests)) return false;
        undo = {move ? Undo::Move : Undo::Created, pairs};
        return true;
    };
    auto paste = [&](Tab& tb) {
        if (clip.empty()) return;
        if (transfer(clip, tb.path, clipCut) && clipCut) clip.clear();
    };
    auto names = [&](const Tab& tb) {
        std::vector<std::string> v;
        for (const auto& e : tb.all) v.push_back(e.name);
        return v;
    };
    auto selectName = [&](Tab& tb, const std::string& nm) {
        for (int i = 0; i < (int)tb.shown.size(); ++i)
            if (tb.shown[(size_t)i].name == nm) { tb.sel = tb.anchor = i; tb.picked = {nm}; }
    };
    auto startRename = [&](Tab& tb) {
        const auto v = pickedNames(tb);
        if (v.size() != 1) { status = "escolha um só item para mudar o nome"; return; }
        for (const auto& e : tb.all) if (e.name == v[0]) beginRename(e.name, e.dir);
    };
    auto commitRename = [&](Tab& tb) {
        if (!ren.on) return;
        ren.on = false;
        if (ren.text == ren.from) return;
        const std::string why = renameProblem(ren.from, ren.text, names(tb));
        if (!why.empty()) { status = why; return; }
        if (std::rename(join(tb.path, ren.from).c_str(), join(tb.path, ren.text).c_str()) != 0) {
            status = std::string("não foi possível mudar o nome: ") + std::strerror(errno);
            return;
        }
        status = "«" + ren.from + "» passou a «" + ren.text + "»";
        undo = {Undo::Rename, {{join(tb.path, ren.from), join(tb.path, ren.text)}}};
        const std::string nm = ren.text;
        reload(tb);
        selectName(tb, nm);
    };
    auto trash = [&](Tab& tb) {
        const auto ps = pickedPaths(tb);
        if (ps.empty()) return;
        // gio trash: vai para o Lixo (recuperável), nunca apaga de vez.
        std::vector<std::string> args{"gio", "trash", "--"};
        args.insert(args.end(), ps.begin(), ps.end());
        signal(SIGCHLD, SIG_DFL);
        const int code = runWait(args);
        signal(SIGCHLD, SIG_IGN);
        status = code == 0 ? (ps.size() == 1 ? "enviado para o Lixo" : std::to_string(ps.size()) + " itens enviados para o Lixo")
                           : "não foi possível enviar para o Lixo";
        if (code == 0) { undo = {Undo::Trashed, {}}; for (const auto& p : ps) undo.pairs.push_back({p, ""}); }
        tb.picked.clear();
        reload(tb);
    };
    auto newItem = [&](Tab& tb, bool folder) {
        const std::string nm = uniqueName(folder ? "Nova pasta" : "Novo documento de texto.txt", names(tb));
        const std::string p = join(tb.path, nm);
        bool ok = false;
        if (folder) ok = mkdir(p.c_str(), 0755) == 0;
        else { const int fd = open(p.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0644); ok = fd >= 0; if (fd >= 0) close(fd); }
        if (!ok) { status = std::string("não foi possível criar: ") + std::strerror(errno); return; }
        undo = {Undo::Created, {{"", p}}};
        tb.filter.clear();
        reload(tb);
        selectName(tb, nm);
        ensureVisible(tb);
        beginRename(nm, folder);   // como no Windows: já a escrever o nome
    };
    auto showProps = [&](Tab& tb, bool folderItself) {
        props.rows.clear();
        if (folderItself) {
            struct stat st{};
            stat(tb.path.c_str(), &st);
            props.title = tb.path == "/" ? "/" : tb.path.substr(tb.path.find_last_of('/') + 1);
            props.rows = {{"Tipo", "Pasta"}, {"Localização", shortPath(parentOf(tb.path), home)},
                          {"Conteúdo", std::to_string(tb.all.size()) + " itens"}, {"Permissões", permString(st.st_mode)}};
        } else {
            const auto v = pickedNames(tb);
            if (v.empty()) return;
            if (v.size() > 1) {
                long long total = 0;
                int folders = 0;
                for (const auto& e : tb.all)
                    if (std::find(v.begin(), v.end(), e.name) != v.end()) { total += e.dir ? 0 : e.size; folders += e.dir; }
                props.title = std::to_string(v.size()) + " itens selecionados";
                props.rows = {{"Pastas", std::to_string(folders)}, {"Ficheiros", std::to_string((int)v.size() - folders)},
                              {"Tamanho (ficheiros)", humanSize(total)}, {"Localização", shortPath(tb.path, home)}};
            } else {
                const Entry* e = nullptr;
                for (const auto& x : tb.all) if (x.name == v[0]) e = &x;
                if (!e) return;
                char when[40] = "";
                std::strftime(when, sizeof when, "%d/%m/%Y %H:%M", std::localtime(&e->mtime));
                props.title = e->name;
                props.rows = {{"Tipo", typeName(*e)}, {"Localização", shortPath(tb.path, home)}};
                if (e->dir) {
                    bool ok = false;
                    props.rows.push_back({"Conteúdo", std::to_string(listDir(join(tb.path, e->name), true, ok).size()) + " itens"});
                } else {
                    props.rows.push_back({"Tamanho", humanSize(e->size) + " (" + std::to_string(e->size) + " bytes)"});
                }
                props.rows.push_back({"Modificado", when});
                props.rows.push_back({"Permissões", permString(e->mode)});
            }
        }
        props.on = true;
    };
    auto extract = [&](Tab& tb, bool intoFolder) {
        const auto v = pickedNames(tb);
        if (v.size() != 1 || !isArchive(v[0])) return;
        std::string dest = tb.path;
        if (intoFolder) {
            const std::string nm = uniqueName(archiveStem(v[0]), names(tb));
            dest = join(tb.path, nm);
            if (mkdir(dest.c_str(), 0755) != 0) { status = std::string("não foi possível criar a pasta: ") + std::strerror(errno); return; }
        }
        startJob(extractArgs(join(tb.path, v[0]), dest), "a extrair «" + v[0] + "»...",
                 intoFolder ? "extraído para «" + dest.substr(dest.find_last_of('/') + 1) + "»" : "extraído");
    };
    auto compress = [&](Tab& tb) {
        const auto v = pickedNames(tb);
        if (v.empty()) return;
        // Como no Windows: o nome do primeiro item escolhido, sem a extensão se for um ficheiro.
        std::string stem = v[0];
        for (const auto& e : tb.all)
            if (e.name == v[0] && !e.dir)
                if (const size_t dot = stem.find_last_of('.'); dot != std::string::npos && dot > 0) stem = stem.substr(0, dot);
        const std::string out = uniqueName(stem + ".zip", names(tb));
        startJob(compressArgs(tb.path, v, join(tb.path, out)), "a comprimir para «" + out + "»...", "criado «" + out + "»");
    };
    auto copyPath = [&](Tab& tb, bool folderItself) {
        const auto ps = folderItself ? std::vector<std::string>{tb.path} : pickedPaths(tb);
        clipboardText.clear();
        for (const auto& p : ps) clipboardText += (clipboardText.empty() ? "" : "\n") + p;
        XSetSelectionOwner(d, aClipboard, win, CurrentTime);
        XSetSelectionOwner(d, XA_PRIMARY, win, CurrentTime);
        status = ps.size() == 1 ? "caminho copiado" : "caminhos copiados";
    };
    auto terminal = [&](Tab& tb, bool folderItself) {
        std::string dir = tb.path;
        if (!folderItself) {
            const auto v = pickedNames(tb);
            for (const auto& e : tb.all) if (v.size() == 1 && e.name == v[0] && e.dir) dir = join(tb.path, e.name);
        }
        spawn({"xterm"}, dir);
    };
    // Desfazer: renomear e mover voltam atrás; o que foi criado ou copiado vai para o Lixo
    // (recuperável); o que foi para o Lixo volta ao sítio (lido do .trashinfo mais recente).
    auto doUndo = [&](Tab& tb) {
        if (busy) { status = "espere que a operação acabe"; return; }
        if (undo.kind == Undo::Nothing) { status = "nada para desfazer"; return; }
        int done = 0;
        if (undo.kind == Undo::Rename || undo.kind == Undo::Move) {
            for (const auto& [from, to] : undo.pairs) {
                struct stat st{};
                if (stat(from.c_str(), &st) == 0) continue;   // o sítio antigo foi ocupado entretanto: não toca
                done += std::rename(to.c_str(), from.c_str()) == 0;
            }
        } else if (undo.kind == Undo::Created) {
            std::vector<std::string> args{"gio", "trash", "--"};
            for (const auto& pr : undo.pairs) args.push_back(pr.second);
            signal(SIGCHLD, SIG_DFL);
            done = runWait(args) == 0 ? (int)undo.pairs.size() : 0;
            signal(SIGCHLD, SIG_IGN);
        } else if (undo.kind == Undo::Trashed) {
            const std::string bin = home + "/.local/share/Trash";
            for (const auto& pr : undo.pairs) {
                std::string best;
                time_t bestT = 0;
                if (DIR* dd = opendir((bin + "/info").c_str())) {
                    while (dirent* e = readdir(dd)) {
                        const std::string nm = e->d_name;
                        if (nm.size() < 11 || nm.compare(nm.size() - 10, 10, ".trashinfo") != 0) continue;
                        std::ifstream in(bin + "/info/" + nm);
                        const std::string text((std::istreambuf_iterator<char>(in)), {});
                        struct stat st{};
                        if (trashInfoPath("\n" + text) == pr.first && stat((bin + "/info/" + nm).c_str(), &st) == 0 && st.st_mtime >= bestT) {
                            bestT = st.st_mtime;
                            best = nm.substr(0, nm.size() - 10);
                        }
                    }
                    closedir(dd);
                }
                struct stat st{};
                if (best.empty() || stat(pr.first.c_str(), &st) == 0) continue;
                if (std::rename((bin + "/files/" + best).c_str(), pr.first.c_str()) == 0) {
                    unlink((bin + "/info/" + best + ".trashinfo").c_str());
                    ++done;
                }
            }
        }
        status = done ? "desfeito" : "não foi possível desfazer (o ficheiro mudou entretanto)";
        undo = {};
        for (auto& x : tabs) reload(x);
        (void)tb;
    };
    auto openWith = [&](Tab& tb) {
        const auto v = pickedNames(tb);
        if (v.size() != 1) return;
        ow = {};
        ow.file = join(tb.path, v[0]);
        ow.mime = firstLine({"file", "-b", "--mime-type", "--", ow.file});
        appsFor(ow.mime, home, ow.rec, ow.other);
        ow.on = true;
    };
    auto launchWith = [&](int idx) {
        const int nr = (int)ow.rec.size();
        if (idx < 0 || idx >= nr + (int)ow.other.size()) return;
        const AppEntry& a = idx < nr ? ow.rec[(size_t)idx] : ow.other[(size_t)(idx - nr)];
        spawn(execArgs(a.exec, ow.file));
        status = "a abrir com " + a.name;
        if (ow.always && !ow.mime.empty()) {
            signal(SIGCHLD, SIG_DFL);
            const int code = runWait({"xdg-mime", "default", a.id, ow.mime});
            signal(SIGCHLD, SIG_IGN);
            status += code == 0 ? " (passa a ser a predefinida)" : " (não foi possível torná-la predefinida)";
        }
        ow.on = false;
    };
    auto runAct = [&](Tab& tb, Act act) {
        switch (act) {
            case A_Open: openEntry(tb, tb.sel); break;
            case A_OpenTab: {
                const auto v = pickedPaths(tb);
                if (v.size() == 1) { tabs.push_back({}); go(tabs.back(), v[0], false); cur = (int)tabs.size() - 1; }
                break;
            }
            case A_Cut: case A_Copy: clip = pickedPaths(tb); clipCut = act == A_Cut; break;
            case A_Paste: paste(tb); break;
            case A_Rename: startRename(tb); break;
            case A_Trash: trash(tb); break;
            case A_ExtractHere: extract(tb, false); break;
            case A_ExtractTo: extract(tb, true); break;
            case A_Zip: compress(tb); break;
            case A_CopyPath: copyPath(tb, false); break;
            case A_Terminal: terminal(tb, false); break;
            case A_Props: showProps(tb, false); break;
            case A_NewFolder: newItem(tb, true); break;
            case A_NewText: newItem(tb, false); break;
            case A_Refresh: reload(tb); status = "atualizado"; break;
            case A_Hidden: hidden = !hidden; for (auto& x : tabs) reload(x); break;
            case A_SelectAll: for (const auto& e : tb.shown) tb.picked.insert(e.name); break;
            case A_OpenWith: openWith(tb); break;
            case A_Undo: doUndo(tb); break;
        }
    };
    // O menu certo para o sítio do clique: sobre itens ou sobre o vazio da pasta.
    auto openMenu = [&](Tab& tb, int x, int y, bool onItems) {
        menu = {};
        menu.open = true;
        menu.x = x; menu.y = y;
        auto& m = menu.items;
        if (onItems) {
            const auto v = pickedNames(tb);
            bool oneDir = false, oneArchive = false;
            if (v.size() == 1)
                for (const auto& e : tb.all) if (e.name == v[0]) { oneDir = e.dir; oneArchive = !e.dir && isArchive(e.name); }
            m.push_back({"Abrir", "Enter", A_Open, v.size() == 1});
            if (oneDir) m.push_back({"Abrir num novo separador", "", A_OpenTab});
            if (v.size() == 1) m.push_back({"Abrir com…", "", A_OpenWith});
            if (oneArchive) {
                m.push_back({"Extrair aqui", "", A_ExtractHere, true, true});
                m.push_back({"Extrair para «" + archiveStem(v[0]) + "/»", "", A_ExtractTo});
            }
            m.push_back({"Cortar", "Ctrl+X", A_Cut, true, true});
            m.push_back({"Copiar", "Ctrl+C", A_Copy});
            m.push_back({"Colar", "Ctrl+V", A_Paste, !clip.empty()});
            m.push_back({"Mudar o nome", "F2", A_Rename, v.size() == 1, true});
            m.push_back({"Eliminar", "Delete", A_Trash});
            m.push_back({"Comprimir para ficheiro ZIP", "", A_Zip, true, true});
            m.push_back({"Copiar caminho", "", A_CopyPath});
            if (oneDir) m.push_back({"Abrir no terminal", "", A_Terminal});
            m.push_back({"Propriedades", "Alt+Enter", A_Props, true, true});
        } else {
            m.push_back({"Nova pasta", "Ctrl+Shift+N", A_NewFolder});
            m.push_back({"Novo documento de texto", "", A_NewText});
            m.push_back({"Colar", "Ctrl+V", A_Paste, !clip.empty(), true});
            m.push_back({"Desfazer", "Ctrl+Z", A_Undo, undo.kind != Undo::Nothing});
            m.push_back({"Selecionar tudo", "Ctrl+A", A_SelectAll, !tb.shown.empty()});
            m.push_back({"Abrir no terminal", "", A_Terminal, true, true});
            m.push_back({hidden ? "Esconder ficheiros ocultos" : "Mostrar ficheiros ocultos", "Ctrl+H", A_Hidden});
            m.push_back({"Atualizar", "F5", A_Refresh});
            m.push_back({"Propriedades da pasta", "", A_Props, true, true});
        }
    };
    bool menuFolder = false;   // o menu aberto é o da pasta (vazio)
    auto pickMenu = [&](Tab& tb, int i) {
        if (i < 0 || i >= (int)menu.items.size() || !menu.items[(size_t)i].enabled) return;
        const Act act = menu.items[(size_t)i].act;
        menu.open = false;
        if (menuFolder && act == A_Props) { showProps(tb, true); return; }
        if (menuFolder && act == A_Terminal) { terminal(tb, true); return; }
        runAct(tb, act);
    };

    for (;;) {
        // Operação em curso: espera sem bloquear e recarrega quando acabar.
        if (busy > 0) {
            // Progresso: mede o destino de 400 em 400 ms (e anima a barra sem total).
            const auto now = std::chrono::steady_clock::now();
            if (now - job.measured > std::chrono::milliseconds(job.total > 0 ? 400 : 120)) {
                job.measured = now;
                if (job.total > 0) { long long done = 0; for (const auto& p : job.dests) done += treeSize(p); job.done = done; }
                paint();
            }
            int st = 0;
            if (waitpid(busy, &st, WNOHANG) == busy) {
                const bool cancelled = job.cancelled;   // o grupo todo recebeu SIGTERM
                status = cancelled ? "cancelado"
                       : WIFEXITED(st) && WEXITSTATUS(st) == 0 ? busyDone : "falhou (veja permissões, espaço livre ou se o arquivo está bom)";
                // Cópia cancelada: as cópias (sempre em nomes novos) ficariam a meio; vão para o Lixo.
                if (cancelled && !job.dests.empty()) {
                    std::vector<std::string> args{"gio", "trash", "--"};
                    for (const auto& p : job.dests) { struct stat sx{}; if (lstat(p.c_str(), &sx) == 0) args.push_back(p); }
                    if (args.size() > 3 && runWait(args) == 0) status = "cancelado; as cópias incompletas foram para o Lixo";
                    undo = {};
                }
                busy = 0;
                signal(SIGCHLD, SIG_IGN);
                for (auto& tb : tabs) reload(tb);
                paint();
            }
            if (!XPending(d)) { usleep(100000); continue; }
        }
        if (glass.wait() >= 0 && !XPending(d)) {   // vidro por refazer: espera só até lá
            pollfd pf{ConnectionNumber(d), POLLIN, 0};
            poll(&pf, 1, glass.wait());
            if (glass.due(d, win)) paint();
            if (!XPending(d)) continue;
        }
        XEvent ev;
        XNextEvent(d, &ev);
        glass.event(ev);
        Tab& tb = tabs[(size_t)cur];
        if (nigor_appearance::changed(d, ev)) { paint(); continue; }
        if (ev.type == ClientMessage && ev.xclient.message_type == aStatus) {
            xd.accepted = ev.xclient.data.l[1] & 1;
            continue;
        }
        if (ev.type == ClientMessage && ev.xclient.message_type == aFinished) { xd = {}; continue; }
        if (ev.type == ClientMessage && (Atom)ev.xclient.data.l[0] == del) break;
        if (ev.type == SelectionRequest) {   // alguém cola o caminho copiado
            XSelectionRequestEvent& rq = ev.xselectionrequest;
            XSelectionEvent ans{};
            ans.type = SelectionNotify; ans.requestor = rq.requestor; ans.selection = rq.selection;
            ans.target = rq.target; ans.time = rq.time; ans.property = None;
            const Atom prop = rq.property == None ? rq.target : rq.property;
            if (rq.target == aTargets) {
                const Atom offer[] = {aTargets, utf8, XA_STRING, aUriList};
                XChangeProperty(d, rq.requestor, prop, XA_ATOM, 32, PropModeReplace, (const unsigned char*)offer,
                                rq.selection == aXdndSel ? 4 : 3);
                ans.property = prop;
            } else if (rq.selection == aXdndSel && (rq.target == aUriList || rq.target == utf8 || rq.target == XA_STRING)) {
                XChangeProperty(d, rq.requestor, prop, rq.target, 8, PropModeReplace,
                                (const unsigned char*)xd.uris.data(), (int)xd.uris.size());
                ans.property = prop;
            } else if (rq.target == utf8 || rq.target == XA_STRING) {
                XChangeProperty(d, rq.requestor, prop, rq.target, 8, PropModeReplace,
                                (const unsigned char*)clipboardText.data(), (int)clipboardText.size());
                ans.property = prop;
            }
            XSendEvent(d, rq.requestor, False, 0, (XEvent*)&ans);
            continue;
        }
        if (ev.type == ConfigureNotify && ev.xconfigure.window == win) {
            glass.moved();
            if (ev.xconfigure.width != W || ev.xconfigure.height != H) { W = ev.xconfigure.width; H = ev.xconfigure.height; paint(); }
            continue;
        }
        if (ev.type == Expose && ev.xexpose.count == 0) { paint(); continue; }
        if (ev.type == MotionNotify && drag.armed) {   // arrastar itens
            drag.x = ev.xmotion.x; drag.y = ev.xmotion.y;
            if (!drag.active && std::abs(drag.x - drag.x0) + std::abs(drag.y - drag.y0) > 6) drag.active = true;
            if (!drag.active) continue;
            const bool outside = drag.x < 0 || drag.y < 0 || drag.x >= W || drag.y >= H;
            if (outside) {   // fora da janela: outra aplicação que aceite ficheiros (XDND)
                int version = 0;
                const Window target = xdndTarget(ev.xmotion.x_root, ev.xmotion.y_root, version);
                if (target != xd.target) {
                    if (xd.target) xdndSend(xd.target, aLeave, 0, 0, 0, 0);
                    xd.target = target; xd.version = std::min(version, 5); xd.accepted = false;
                    if (target) xdndSend(target, aEnter, (long)xd.version << 24, (long)aUriList, (long)utf8, None);
                }
                if (xd.target)
                    xdndSend(xd.target, aPosition, 0, ((long)ev.xmotion.x_root << 16) | (ev.xmotion.y_root & 0xffff),
                             (long)ev.xmotion.time, (long)aCopy);
                if (!drag.target.empty()) { drag.target.clear(); paint(); }
                continue;
            }
            if (xd.target) { xdndSend(xd.target, aLeave, 0, 0, 0, 0); xd = {}; }
            drag.copy = ev.xmotion.state & ControlMask;
            std::string target, label;
            for (const Hit& ht : hits) {
                if (drag.x < ht.x || drag.x >= ht.x + ht.w || drag.y < ht.y || drag.y >= ht.y + ht.h) continue;
                if (ht.kind == 7) {
                    const Entry& e = tb.shown[(size_t)ht.idx];
                    if (e.dir && !isPicked(tb, ht.idx)) { target = join(tb.path, e.name); label = e.name; }
                    break;
                }
                if (ht.kind == 6) { target = places[(size_t)ht.idx].path; label = places[(size_t)ht.idx].label; break; }
            }
            if (target == tb.path) target.clear();
            drag.target = target; drag.targetLabel = label;
            paint();
            continue;
        }
        if (ev.type == ButtonRelease && ev.xbutton.button == 1 && drag.armed) {
            if (drag.active && xd.target) {   // largar noutra aplicação: ela pede a lista pela seleção XdndSelection
                if (xd.accepted) {
                    xd.uris.clear();
                    for (const auto& p : pickedPaths(tb)) xd.uris += fileUri(p) + "\r\n";
                    XSetSelectionOwner(d, aXdndSel, win, ev.xbutton.time);
                    xdndSend(xd.target, aDrop, 0, (long)ev.xbutton.time, 0, 0);
                    xd.dropped = true;
                    status = "entregue a outra aplicação";
                } else {
                    xdndSend(xd.target, aLeave, 0, 0, 0, 0);
                    status = "essa aplicação não aceita ficheiros";
                    xd = {};
                }
            } else if (drag.active && !drag.target.empty()) {
                if (drag.target == places[7].path) trash(tb);   // largar no Lixo = eliminar (recuperável)
                else transfer(pickedPaths(tb), drag.target, !drag.copy);
            } else if (!drag.active && !drag.deferPick.empty()) {   // clique simples num item já escolhido
                tb.picked = {drag.deferPick};
            }
            drag = {};
            paint();
            continue;
        }
        if (ev.type == MotionNotify && ow.on) {
            int hv = -1;
            for (const Hit& ht : hits)
                if (ht.kind == 11 && ev.xmotion.x >= ht.x && ev.xmotion.x < ht.x + ht.w && ev.xmotion.y >= ht.y && ev.xmotion.y < ht.y + ht.h) hv = ht.idx;
            if (hv != ow.hover) { ow.hover = hv; paint(); }
            continue;
        }
        if (ev.type == MotionNotify) {   // só o menu reage ao passar do rato
            if (!menu.open) continue;
            int hv = -1;
            for (const Hit& ht : hits)
                if (ht.kind == 8 && ev.xmotion.x >= ht.x && ev.xmotion.x < ht.x + ht.w && ev.xmotion.y >= ht.y && ev.xmotion.y < ht.y + ht.h) hv = ht.idx;
            if (hv != menu.hover) { menu.hover = hv; paint(); }
            continue;
        }
        if (ev.type == ButtonPress) {
            const int bx = ev.xbutton.x, by = ev.xbutton.y, btn = (int)ev.xbutton.button;
            const bool ctrl = ev.xbutton.state & ControlMask, shift = ev.xbutton.state & ShiftMask;
            if (props.on) { props.on = false; paint(); continue; }
            if (ow.on) {   // janela «Abrir com…»
                if (btn == 4 || btn == 5) { ow.scroll += btn == 5 ? 3 * rowH : -3 * rowH; ow.scroll = std::max(0, ow.scroll); paint(); continue; }
                int kind = -1, idx = -1;
                for (const Hit& ht : hits)
                    if (bx >= ht.x && bx < ht.x + ht.w && by >= ht.y && by < ht.y + ht.h) { kind = ht.kind; idx = ht.idx; break; }
                if (kind == 11) launchWith(idx);
                else if (kind == 12) ow.always = !ow.always;
                else if (kind == 13 || kind == -1 || (kind != 14 && kind != 12)) ow.on = false;
                paint();
                continue;
            }
            if (btn == 1) {   // «Cancelar» da operação em curso
                bool cancelled = false;
                for (const Hit& ht : hits)
                    if (ht.kind == 15 && bx >= ht.x && bx < ht.x + ht.w && by >= ht.y && by < ht.y + ht.h && busy > 0) {
                        kill(-busy, SIGTERM);
                        job.cancelled = true;
                        cancelled = true;
                    }
                if (cancelled) { paint(); continue; }
            }
            if (menu.open) {   // escolher um item, ou clicar fora para fechar
                int chosen = -1;
                for (const Hit& ht : hits)
                    if (ht.kind == 8 && bx >= ht.x && bx < ht.x + ht.w && by >= ht.y && by < ht.y + ht.h) chosen = ht.idx;
                menu.open = false;
                if (chosen >= 0 && btn == 1) { menu.open = true; pickMenu(tb, chosen); }
                paint();
                continue;
            }
            if (ren.on) commitRename(tb);   // clicar fora confirma, como no Windows
            if (btn == 4 || btn == 5) {
                const int step = grid ? gridCols() : 3;
                tb.scroll = std::max(0, tb.scroll + (btn == 5 ? step : -step));
                tb.scroll = std::min(tb.scroll, grid ? std::max(0, ((int)tb.shown.size() + step - 1) / step - gridRows()) * step
                                                     : std::max(0, (int)tb.shown.size() - visibleRows()));
                tb.sel = std::clamp(tb.sel, tb.scroll, std::max(tb.scroll, tb.scroll + visibleRows() - 1));
                paint();
                continue;
            }
            if (btn == 8 && !tb.back.empty()) { tb.fwd.push_back(tb.path); const std::string p = tb.back.back(); tb.back.pop_back(); go(tb, p, false); paint(); continue; }
            static Time lastClick = 0;
            static int lastIdx = -1;
            for (const Hit& ht : hits) {
                if (bx < ht.x || bx >= ht.x + ht.w || by < ht.y || by >= ht.y + ht.h) continue;
                if (btn == 3 && ht.kind == 7) {   // clique direito num item: se não estava escolhido, passa a ser só ele
                    if (!isPicked(tb, ht.idx)) { tb.picked = {tb.shown[(size_t)ht.idx].name}; tb.sel = tb.anchor = ht.idx; }
                    menuFolder = false;
                    openMenu(tb, bx, by, true);
                    break;
                }
                if (btn == 3 && ht.kind == 9) { tb.picked.clear(); menuFolder = true; openMenu(tb, bx, by, false); break; }
                if (btn != 1) break;
                switch (ht.kind) {
                    case 0: cur = ht.idx; break;
                    case 1: tabs.erase(tabs.begin() + ht.idx); cur = std::min(cur, (int)tabs.size() - 1); break;
                    case 2: { const std::string p = tb.path; tabs.push_back({}); go(tabs.back(), p, false); cur = (int)tabs.size() - 1; break; }
                    case 3: if (!tb.back.empty()) { tb.fwd.push_back(tb.path); const std::string p = tb.back.back(); tb.back.pop_back(); go(tb, p, false); } break;
                    case 4: if (!tb.fwd.empty()) { tb.back.push_back(tb.path); const std::string p = tb.fwd.back(); tb.fwd.pop_back(); go(tb, p, false); } break;
                    case 5: go(tb, parentOf(tb.path)); break;
                    case 6: mkdir(places[(size_t)ht.idx].path.c_str(), 0755); go(tb, places[(size_t)ht.idx].path); break;
                    case 16: grid = !grid; tb.scroll = 0; ensureVisible(tb); break;
                    case 7: {
                        const std::string nm = tb.shown[(size_t)ht.idx].name;
                        if (ctrl) {   // Ctrl+clique: junta ou tira da seleção
                            if (tb.picked.empty()) tb.picked.insert(tb.shown[(size_t)tb.sel].name);
                            if (!tb.picked.erase(nm)) tb.picked.insert(nm);
                            tb.sel = tb.anchor = ht.idx;
                        } else if (shift) {   // Shift+clique: do âncora até aqui
                            tb.picked.clear();
                            for (int i : rangeOf(tb.anchor, ht.idx)) tb.picked.insert(tb.shown[(size_t)i].name);
                            tb.sel = ht.idx;
                        } else if (ht.idx == lastIdx && ev.xbutton.time - lastClick < 400) {
                            openEntry(tb, ht.idx);
                        } else {
                            // Num item já escolhido entre vários, a seleção só muda se não arrastar.
                            if (tb.picked.size() > 1 && tb.picked.count(nm)) drag.deferPick = nm;
                            else tb.picked = {nm};
                            tb.sel = tb.anchor = ht.idx;
                            drag.armed = true;
                            drag.x0 = drag.x = bx; drag.y0 = drag.y = by;
                        }
                        lastIdx = ht.idx;
                        lastClick = ev.xbutton.time;
                        break;
                    }
                    case 9: tb.picked.clear(); break;
                }
                break;
            }
            paint();
            continue;
        }
        if (ev.type != KeyPress) continue;
        char text[32] = {};
        KeySym ks = 0;
        const int n = XLookupString(&ev.xkey, text, sizeof text - 1, &ks, nullptr);
        const bool ctrl = ev.xkey.state & ControlMask, shift = ev.xkey.state & ShiftMask, alt = ev.xkey.state & Mod1Mask;
        if (props.on) { if (ks == XK_Escape || ks == XK_Return || ks == XK_KP_Enter) { props.on = false; paint(); } continue; }
        if (ow.on) { if (ks == XK_Escape) { ow.on = false; paint(); } continue; }
        if (menu.open) {   // teclado no menu: setas, Enter, Esc
            const int cnt = (int)menu.items.size();
            if (ks == XK_Escape) menu.open = false;
            else if (ks == XK_Down || ks == XK_Up) {   // salta os itens desativados
                const int step = ks == XK_Down ? 1 : cnt - 1;
                int i = menu.hover < 0 ? (ks == XK_Down ? cnt - 1 : 0) : menu.hover;
                for (int k = 0; k < cnt; ++k) {
                    i = (i + step) % cnt;
                    if (menu.items[(size_t)i].enabled) break;
                }
                menu.hover = i;
            } else if (ks == XK_Return || ks == XK_KP_Enter) pickMenu(tb, menu.hover);
            paint();
            continue;
        }
        if (ren.on) {   // a escrever o nome novo (cursor que anda; o escolhido é substituído)
            auto prev = [&](size_t i) { if (i == 0) return (size_t)0; do --i; while (i > 0 && ((unsigned char)ren.text[i] & 0xc0) == 0x80); return i; };
            auto dropPick = [&] { if (ren.pick) { ren.text.erase(0, ren.pick); ren.caret = 0; ren.pick = 0; return true; } return false; };
            if (ks == XK_Return || ks == XK_KP_Enter) commitRename(tb);
            else if (ks == XK_Escape) ren.on = false;
            else if (ks == XK_Left) { ren.caret = ren.pick ? 0 : prev(ren.caret); ren.pick = 0; }
            else if (ks == XK_Right) { ren.caret = ren.pick ? ren.pick : std::min(ren.text.size(), ren.caret + nigor_text::step(ren.text, ren.caret)); ren.pick = 0; }
            else if (ks == XK_Home) { ren.caret = 0; ren.pick = 0; }
            else if (ks == XK_End) { ren.caret = ren.text.size(); ren.pick = 0; }
            else if (ctrl && (ks == XK_a || ks == XK_A)) { ren.pick = ren.caret = ren.text.size(); }
            else if (ks == XK_BackSpace) {
                if (!dropPick() && ren.caret > 0) { const size_t p = prev(ren.caret); ren.text.erase(p, ren.caret - p); ren.caret = p; }
            } else if (ks == XK_Delete) {
                if (!dropPick() && ren.caret < ren.text.size()) ren.text.erase(ren.caret, nigor_text::step(ren.text, ren.caret));
            } else if (!ctrl && n > 0 && (unsigned char)text[0] >= 0x20 && ren.text.size() < 255) {
                dropPick();
                const std::string add = nigor_text::utf8(std::string(text, (size_t)n));
                ren.text.insert(ren.caret, add);
                ren.caret += add.size();
            }
            paint();
            continue;
        }
        const int last = (int)tb.shown.size() - 1;
        auto moveTo = [&](int i) {   // setas: o cursor anda; com Shift, alarga a seleção
            i = std::clamp(i, 0, std::max(0, last));
            if (shift && !tb.shown.empty()) {
                tb.picked.clear();
                for (int k : rangeOf(tb.anchor, i)) tb.picked.insert(tb.shown[(size_t)k].name);
            } else {
                tb.picked.clear();
                tb.anchor = i;
            }
            tb.sel = i;
        };
        if (ctrl && (ks == XK_t || ks == XK_T)) { const std::string p = tb.path; tabs.push_back({}); go(tabs.back(), p, false); cur = (int)tabs.size() - 1; }
        else if (ctrl && (ks == XK_w || ks == XK_W)) { if (tabs.size() == 1) break; tabs.erase(tabs.begin() + cur); cur = std::min(cur, (int)tabs.size() - 1); }
        else if (ctrl && (ks == XK_Tab || ks == XK_ISO_Left_Tab)) cur = (cur + (shift ? (int)tabs.size() - 1 : 1)) % (int)tabs.size();
        else if (ctrl && (ks == XK_h || ks == XK_H)) runAct(tb, A_Hidden);
        else if (ctrl && shift && (ks == XK_n || ks == XK_N)) runAct(tb, A_NewFolder);
        else if (ctrl && (ks == XK_a || ks == XK_A)) runAct(tb, A_SelectAll);
        else if (ctrl && (ks == XK_c || ks == XK_C)) runAct(tb, A_Copy);
        else if (ctrl && (ks == XK_x || ks == XK_X)) runAct(tb, A_Cut);
        else if (ctrl && (ks == XK_v || ks == XK_V)) paste(tb);
        else if (ctrl && (ks == XK_z || ks == XK_Z)) doUndo(tb);
        else if (ctrl && (ks == XK_q || ks == XK_Q)) break;
        else if (ks == XK_F2) startRename(tb);
        else if (ks == XK_F5) runAct(tb, A_Refresh);
        else if (ks == XK_Delete) trash(tb);
        else if (ks == XK_Menu || (shift && ks == XK_F10)) {   // tecla de menu: o menu do item, junto dele
            const int y = listTop() + (tb.sel - tb.scroll) * rowH + rowH;
            menuFolder = tb.shown.empty();
            openMenu(tb, sideW + 60, y, !tb.shown.empty());
        }
        else if (alt && (ks == XK_Return || ks == XK_KP_Enter)) showProps(tb, false);
        else if (ks == XK_Return || ks == XK_KP_Enter) {
            const auto v = pickedNames(tb);
            if (v.size() > 1) status = "abra um de cada vez (Enter abre o item com a fita)";
            openEntry(tb, tb.sel);
        }
        else if (ks == XK_Down) moveTo(tb.sel + (grid ? gridCols() : 1));
        else if (ks == XK_Up) moveTo(tb.sel - (grid ? gridCols() : 1));
        else if (grid && !alt && ks == XK_Right) moveTo(tb.sel + 1);
        else if (grid && !alt && ks == XK_Left) moveTo(tb.sel - 1);
        else if (ks == XK_Page_Down) moveTo(tb.sel + visibleRows());
        else if (ks == XK_Page_Up) moveTo(tb.sel - visibleRows());
        else if (ks == XK_Home) moveTo(0);
        else if (ks == XK_End) moveTo(last);
        else if ((alt && ks == XK_Left)) { if (!tb.back.empty()) { tb.fwd.push_back(tb.path); const std::string p = tb.back.back(); tb.back.pop_back(); go(tb, p, false); } }
        else if ((alt && ks == XK_Right)) { if (!tb.fwd.empty()) { tb.back.push_back(tb.path); const std::string p = tb.fwd.back(); tb.fwd.pop_back(); go(tb, p, false); } }
        else if ((alt && ks == XK_Up)) go(tb, parentOf(tb.path));
        else if (ks == XK_BackSpace) {
            if (!tb.filter.empty()) { tb.filter.pop_back(); while (!tb.filter.empty() && ((unsigned char)tb.filter.back() & 0xc0) == 0x80) tb.filter.pop_back(); refilter(tb); }
            else go(tb, parentOf(tb.path));
        }
        else if (ks == XK_Escape) {
            if (!tb.filter.empty()) { tb.filter.clear(); refilter(tb); }
            else if (tb.picked.size() > 1) tb.picked.clear();
            else if (!clip.empty()) clip.clear();
        }
        else if (!ctrl && !alt && n > 0 && (unsigned char)text[0] >= 0x20 && tb.filter.size() < 80) {
            tb.filter += nigor_text::utf8(std::string(text, (size_t)n));
            tb.sel = 0;
            refilter(tb);
        }
        else continue;
        ensureVisible(tabs[(size_t)cur]);
        paint();
    }
    XCloseDisplay(d);
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc > 1 && !std::strcmp(argv[1], "--selftest")) return selftest();
    return run(argc > 1 ? argv[1] : "");
}

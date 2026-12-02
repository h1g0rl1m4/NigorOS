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
// documento de texto. Nomes de ficheiros nunca passam por uma shell: tudo é execvp.
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>

#include "appearance.h"
#include "display_geometry.h"
#include "ember.h"
#include "liquid.h"
#include "text.h"

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <set>
#include <string>
#include <sys/stat.h>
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
    A_CopyPath, A_Terminal, A_Props, A_NewFolder, A_NewText, A_Refresh, A_Hidden, A_SelectAll
};
struct MenuItem { std::string label, keys; Act act; bool enabled = true, sepBefore = false; };

int run(const std::string& start) {
    Display* d = XOpenDisplay(nullptr);
    if (!d) return 1;
    signal(SIGCHLD, SIG_IGN);
    const char* h = std::getenv("HOME");
    const std::string home = h && *h == '/' ? h : "/";
    using namespace nigor_appearance;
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
    int W = std::min(1000, mon.w - 80), H = std::min(640, mon.h - 120);
    XSetWindowAttributes a{};
    a.background_pixel = col(t.surface);
    a.event_mask = ExposureMask | KeyPressMask | ButtonPressMask | PointerMotionMask | StructureNotifyMask;
    const Window win = XCreateWindow(d, DefaultRootWindow(d), mon.x + (mon.w - W) / 2, mon.y + (mon.h - H) / 2, W, H, 0,
                                     CopyFromParent, InputOutput, CopyFromParent, CWBackPixel | CWEventMask, &a);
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

    const int rowH = body.height() + 2 * s2, tabH = small.height() + 2 * s2, toolH = body.height() + 2 * s2 + 2 * s2;
    const int sideW = std::max(180, nigor_text::width(d, body, "Ambiente de trabalho") + 16 + s1 + s2 + 2 * s3);
    auto listTop = [&] { return tabH + toolH + rowH; };   // separadores, ferramentas, cabeçalho
    auto visibleRows = [&] { return std::max(1, (H - listTop() - small.height() - 2 * s2) / rowH); };
    auto ensureVisible = [&](Tab& tb) {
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

    nigor_liquid::WindowGlass glass;   // o vidro do menu Iniciar sobre o papel de parede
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
        const int fx = s3 + 3 * (bh + s1) + s2, fw = W - fx - s3;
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
        for (int i = 0; i < (int)places.size(); ++i) {
            const int y = sy0 + s2 + i * rowH;
            const bool here = tb.path == places[(size_t)i].path;
            if (here) {
                ember::rounded(d, buf, gc, s2, y, sideW - 2 * s2, rowH, r1, col(t.raised));
                XSetForeground(d, gc, col(t.accent));
                XFillRectangle(d, buf, gc, s2, y + s2, 3, (unsigned)(rowH - 2 * s2));
            }
            ember::icon(d, buf, gc, i == (int)places.size() - 1 ? 6 : 2, s3 + s1, y + (rowH - 16) / 2, col(here ? t.accent : t.textDim));
            XSetForeground(d, gc, col(here ? t.text : t.textDim));
            nigor_text::draw(d, buf, gc, body, s3 + s1 + 16 + s2, nigor_text::baseline(y, rowH, body), places[(size_t)i].label);
            hits.push_back({0, y, sideW, rowH, 6, i});
        }

        // cabeçalho e lista
        const int lx = sideW, lw = W - sideW, dateW = nigor_text::width(d, small, "00/00/0000 00:00") + 2 * s3,
                  sizeW = nigor_text::width(d, small, "000,0 MB") + 2 * s3;
        const int hy = sy0;
        XSetForeground(d, gc, col(glass.dim(t.textDim)));
        nigor_text::draw(d, buf, gc, small, lx + s3 + 16 + s2, nigor_text::baseline(hy, rowH, small), "Nome");
        nigor_text::draw(d, buf, gc, small, W - dateW - sizeW, nigor_text::baseline(hy, rowH, small), "Tamanho");
        nigor_text::draw(d, buf, gc, small, W - dateW, nigor_text::baseline(hy, rowH, small), "Modificado");
        XSetForeground(d, gc, col(t.outline));
        XDrawLine(d, buf, gc, lx + s2, hy + rowH - 1, W - s2, hy + rowH - 1);
        ensureVisible(tb);
        const int vr = visibleRows();
        // O vazio da lista também responde (clique direito: menu da pasta; clique: limpa a seleção).
        hits.push_back({lx, listTop(), lw, vr * rowH, 9, 0});
        if (!tb.ok || tb.shown.empty()) {
            XSetForeground(d, gc, col(glass.dim(t.textDim)));
            const char* msg = !tb.ok ? "Sem acesso a esta pasta" : !tb.filter.empty() ? "Nada corresponde ao filtro" : "Pasta vazia";
            nigor_text::draw(d, buf, gc, body, lx + s4, listTop() + s4 + body.ascent, msg);
        }
        const int nameX = lx + s3 + 16 + s2, nameW = lw - dateW - sizeW - 16 - 3 * s3;
        std::vector<Hit> rows;
        for (int r = 0; r < vr && tb.scroll + r < (int)tb.shown.size(); ++r) {
            const int i = tb.scroll + r, y = listTop() + r * rowH;
            const Entry& e = tb.shown[(size_t)i];
            if (isPicked(tb, i)) ember::rounded(d, buf, gc, lx + s1, y, lw - 2 * s1, rowH, r1, col(t.raised));
            if (i == tb.sel) {
                XSetForeground(d, gc, col(t.accent));
                XFillRectangle(d, buf, gc, lx + s1, y + s2, 3, (unsigned)(rowH - 2 * s2));
            }
            const bool cut = clipCut && std::find(clip.begin(), clip.end(), join(tb.path, e.name)) != clip.end();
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
            if (!e.dir) nigor_text::draw(d, buf, gc, small, W - dateW - sizeW, nigor_text::baseline(y, rowH, small), humanSize(e.size));
            char when[32] = "";
            if (e.mtime) std::strftime(when, sizeof when, "%d/%m/%Y %H:%M", std::localtime(&e.mtime));
            nigor_text::draw(d, buf, gc, small, W - dateW, nigor_text::baseline(y, rowH, small), when);
            rows.push_back({lx, y, lw, rowH, 7, i});
        }
        hits.insert(hits.begin(), rows.begin(), rows.end());   // as linhas ganham ao vazio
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
        nigor_text::draw(d, buf, gc, small, lx + s3, fy + s2 + small.ascent, nigor_text::fit(d, small, foot, lw - 2 * s3));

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
    pid_t busy = 0;
    std::string busyDone;
    auto startJob = [&](const std::vector<std::string>& args, const std::string& doing, const std::string& done) {
        if (busy) { status = "espere: ainda está a decorrer outra operação"; return false; }
        signal(SIGCHLD, SIG_DFL);
        busy = fork();
        if (busy == 0) {
            const int null = open("/dev/null", O_RDWR);
            if (null >= 0) { dup2(null, 0); dup2(null, 1); dup2(null, 2); }
            std::vector<char*> av;
            for (const auto& s : args) av.push_back(const_cast<char*>(s.c_str()));
            av.push_back(nullptr);
            execvp(av[0], av.data());
            _exit(127);
        }
        if (busy < 0) { busy = 0; signal(SIGCHLD, SIG_IGN); status = "não foi possível iniciar"; return false; }
        status = doing;
        busyDone = done;
        return true;
    };
    auto paste = [&](Tab& tb) {
        if (clip.empty()) return;
        std::vector<std::string> args{clipCut ? "mv" : "cp", "-n"};
        if (!clipCut) args.push_back("-r");
        args.push_back("--");
        for (const auto& c : clip) args.push_back(c);
        args.push_back(tb.path);
        if (startJob(args, clipCut ? "a mover..." : "a copiar...", clipCut ? "movido" : "copiado") && clipCut) clip.clear();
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
            int st = 0;
            if (waitpid(busy, &st, WNOHANG) == busy) {
                status = WIFEXITED(st) && WEXITSTATUS(st) == 0 ? busyDone : "falhou (veja permissões, espaço livre ou se o arquivo está bom)";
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
        Tab& tb = tabs[(size_t)cur];
        if (nigor_appearance::changed(d, ev)) { paint(); continue; }
        if (ev.type == ClientMessage && (Atom)ev.xclient.data.l[0] == del) break;
        if (ev.type == SelectionRequest) {   // alguém cola o caminho copiado
            XSelectionRequestEvent& rq = ev.xselectionrequest;
            XSelectionEvent ans{};
            ans.type = SelectionNotify; ans.requestor = rq.requestor; ans.selection = rq.selection;
            ans.target = rq.target; ans.time = rq.time; ans.property = None;
            const Atom prop = rq.property == None ? rq.target : rq.property;
            if (rq.target == aTargets) {
                const Atom offer[] = {aTargets, utf8, XA_STRING};
                XChangeProperty(d, rq.requestor, prop, XA_ATOM, 32, PropModeReplace, (const unsigned char*)offer, 3);
                ans.property = prop;
            } else if (rq.target == utf8 || rq.target == XA_STRING) {
                XChangeProperty(d, rq.requestor, prop, rq.target, 8, PropModeReplace,
                                (const unsigned char*)clipboardText.data(), (int)clipboardText.size());
                ans.property = prop;
            }
            XSendEvent(d, rq.requestor, False, 0, (XEvent*)&ans);
            continue;
        }
        if (ev.type == ConfigureNotify) {
            glass.moved();
            if (ev.xconfigure.width != W || ev.xconfigure.height != H) { W = ev.xconfigure.width; H = ev.xconfigure.height; paint(); }
            continue;
        }
        if (ev.type == Expose && ev.xexpose.count == 0) { paint(); continue; }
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
                tb.scroll = std::max(0, tb.scroll + (btn == 5 ? 3 : -3));
                tb.scroll = std::min(tb.scroll, std::max(0, (int)tb.shown.size() - visibleRows()));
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
                            tb.sel = tb.anchor = ht.idx;
                            tb.picked = {nm};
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
        else if (ks == XK_Down) moveTo(tb.sel + 1);
        else if (ks == XK_Up) moveTo(tb.sel - 1);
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

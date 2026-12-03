// nigor-index-watch — mantém o Index (pesquisa do menu) em dia enquanto a sessão corre.
//
// uso: nigor-index-watch            vigia a pasta pessoal (arranca com a sessão)
//      nigor-index-watch --selftest
//
// Vigia com inotify as pastas que o nigor-index lê (sem ocultas, node_modules, __pycache__,
// venv nem as de [index] exclude=). Quando algo é criado, apagado ou mudado de sítio,
// reconstrói o índice 2 s depois do último evento (o nigor-index leva ~0,1 s e corre com
// prioridade mínima). Conteúdo a mudar (só escrever num ficheiro) não muda nomes: não conta.
#include <sys/inotify.h>
#include <sys/wait.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <map>
#include <poll.h>
#include <string>
#include <unistd.h>
#include <vector>

namespace {

// Nome de pasta que o Index nunca lê.
bool skipName(const char* n) {
    return n[0] == '.' || !std::strcmp(n, "node_modules") || !std::strcmp(n, "__pycache__") || !std::strcmp(n, "venv");
}
// `path` está dentro de uma das exclusões (ou é uma delas)?
bool excluded(const std::string& path, const std::vector<std::string>& ex) {
    for (const auto& e : ex)
        if (!e.empty() && (path == e || path.compare(0, e.size() + 1, e + "/") == 0)) return true;
    return false;
}

// As exclusões vêm do próprio nigor-index (a mesma regra de leitura do settings.conf).
std::vector<std::string> readExclusions() {
    std::vector<std::string> out;
    if (FILE* p = popen("/nigor/bin/nigor-index --exclusoes 2>/dev/null", "r")) {   // comando fixo, sem dados de fora
        char line[4096];
        while (std::fgets(line, sizeof line, p)) {
            std::string s(line);
            while (!s.empty() && (s.back() == '\n' || s.back() == '/')) s.pop_back();
            if (!s.empty()) out.push_back(s);
        }
        pclose(p);
    }
    return out;
}

int selftest() {
    int fail = 0, total = 0;
    auto check = [&](bool ok, const char* what) { ++total; std::printf("%s %s\n", ok ? "PASS" : "FAIL", what); fail += !ok; };
    check(skipName(".cache") && skipName("node_modules") && !skipName("Documentos"), "pastas ignoradas: ocultas e lixo de programação");
    check(excluded("/h/Privado", {"/h/Privado"}) && excluded("/h/Privado/x", {"/h/Privado"}) &&
              !excluded("/h/PrivadoNao", {"/h/Privado"}) && !excluded("/h/a", {}),
          "exclusões: a pasta e o que está dentro, não nomes parecidos");
    // inotify a sério: criar um ficheiro numa pasta vigiada gera um evento.
    char tmpl[] = "/tmp/nigor-index-watch-XXXXXX";
    bool got = false;
    if (mkdtemp(tmpl)) {
        const int fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
        if (fd >= 0 && inotify_add_watch(fd, tmpl, IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO) >= 0) {
            const std::string f = std::string(tmpl) + "/novo.txt";
            if (FILE* x = std::fopen(f.c_str(), "w")) std::fclose(x);
            pollfd pf{fd, POLLIN, 0};
            got = poll(&pf, 1, 1000) > 0;
            unlink(f.c_str());
        }
        if (fd >= 0) close(fd);
        rmdir(tmpl);
    }
    check(got, "inotify: criar um ficheiro avisa");
    std::printf("SUMMARY %d PASS %d FAIL\n", total - fail, fail);
    return fail != 0;
}

struct Watcher {
    int fd = -1;
    std::map<int, std::string> dirs;   // descritor -> pasta
    std::vector<std::string> ex;
    void add(const std::string& dir) {
        if (excluded(dir, ex)) return;
        const int wd = inotify_add_watch(fd, dir.c_str(),
                                         IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_DELETE_SELF | IN_ONLYDIR);
        if (wd < 0) return;   // sem permissão ou limite de vigias: essa pasta fica para o rebuild periódico
        dirs[wd] = dir;
        DIR* d = opendir(dir.c_str());
        if (!d) return;
        while (dirent* e = readdir(d)) {
            if (!std::strcmp(e->d_name, ".") || !std::strcmp(e->d_name, "..") || skipName(e->d_name)) continue;
            if (e->d_type == DT_DIR) add(dir + "/" + e->d_name);
        }
        closedir(d);
    }
};

void reindex() {
    const pid_t pid = fork();
    if (pid == 0) { execl("/nigor/bin/nigor-index", "nigor-index", (char*)nullptr); _exit(127); }
    if (pid > 0) waitpid(pid, nullptr, 0);
}

}  // namespace

int main(int argc, char** argv) {
    if (argc > 1 && !std::strcmp(argv[1], "--selftest")) return selftest();
    const char* h = std::getenv("HOME");
    if (!h || *h != '/') return 1;
    Watcher w;
    w.fd = inotify_init1(IN_CLOEXEC);
    if (w.fd < 0) { std::perror("nigor-index-watch: inotify"); return 1; }
    w.ex = readExclusions();
    w.add(h);
    reindex();   // começa em dia
    char buf[64 * 1024] __attribute__((aligned(8)));
    bool pending = false;
    for (;;) {
        pollfd pf{w.fd, POLLIN, 0};
        const int r = poll(&pf, 1, pending ? 2000 : -1);
        if (r == 0 && pending) { pending = false; reindex(); continue; }   // 2 s de sossego: atualiza
        if (r < 0) { if (errno == EINTR) continue; return 1; }
        const ssize_t n = read(w.fd, buf, sizeof buf);
        for (ssize_t at = 0; at < n;) {
            const auto* ev = reinterpret_cast<const inotify_event*>(buf + at);
            at += (ssize_t)(sizeof(inotify_event) + ev->len);
            if (ev->mask & IN_IGNORED) { w.dirs.erase(ev->wd); continue; }
            const auto it = w.dirs.find(ev->wd);
            if (it == w.dirs.end()) continue;
            if (ev->len && skipName(ev->name)) continue;
            pending = true;
            // Pasta nova (ou chegada de fora): passa a ser vigiada também.
            if ((ev->mask & IN_ISDIR) && (ev->mask & (IN_CREATE | IN_MOVED_TO)) && ev->len) w.add(it->second + "/" + ev->name);
        }
    }
}

// icon_image.h — ícones de aplicações sem X: PNG/XPM, escala com alfa e procura
// nos temas de ícones (freedesktop). Extraído da barra para o menu o poder usar;
// o comportamento é o mesmo. Tudo em nigor_icon (a barra faz using namespace).
#pragma once

#include <X11/Xlib.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <map>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>
#include <zlib.h>

namespace nigor_icon {

// Ligação X usada só para nomes de cores X11 nos XPM ("white", "grey40"); sem ela, preto.
inline Display* gColorDisplay = nullptr;

struct Image {
    int w = 0, h = 0;
    std::vector<uint32_t> px;  // 0xAARRGGBB, alfa reto (como _NET_WM_ICON)
    bool ok() const { return w > 0 && h > 0 && px.size() == (size_t)w * h; }
};

constexpr int kIconSourceMax = 1024;                 // lado máximo de uma fonte
constexpr size_t kIconPixelMax = 1024u * 1024u;      // teto de píxeis por fonte
constexpr size_t kPngMaxBytes = 4u * 1024u * 1024u;  // teto de um PNG em disco
constexpr size_t kPngRawMax = 20u * 1024u * 1024u;   // teto da imagem descomprimida
constexpr size_t kXpmMaxBytes = 2u * 1024u * 1024u;
// ---- leitura de ficheiros ----
inline bool fileExists(const std::string& path) {
    struct stat st{};
    return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}
inline bool readFile(const std::string& path, std::vector<unsigned char>& out, size_t limit) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    struct stat st{};
    const bool bad = fstat(fileno(f), &st) != 0 || !S_ISREG(st.st_mode) ||
                     st.st_size <= 0 || (size_t)st.st_size > limit;
    if (bad) { fclose(f); return false; }
    out.resize((size_t)st.st_size);
    const size_t got = fread(out.data(), 1, out.size(), f);
    fclose(f);
    if (got != out.size()) { out.clear(); return false; }
    return true;
}
inline uint32_t be32(const unsigned char* p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}
inline int hexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
inline std::string lower(std::string s) {
    for (char& c : s) c = (char)tolower((unsigned char)c);
    return s;
}
inline std::string baseName(const std::string& path) {
    const size_t slash = path.find_last_of('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}
inline std::string firstToken(const std::string& line) {
    const size_t b = line.find_first_not_of(" \t");
    if (b == std::string::npos) return "";
    const size_t e = line.find_first_of(" \t", b);
    return line.substr(b, e == std::string::npos ? std::string::npos : e - b);
}

// ---- PNG ----
inline unsigned sampleBits(const unsigned char* row, int bits, size_t index) {
    switch (bits) {
        case 1: return (unsigned)((row[index >> 3] >> (7 - (index & 7))) & 1u);
        case 2: return (unsigned)((row[index >> 2] >> (6 - 2 * (index & 3))) & 3u);
        case 4: return (unsigned)((row[index >> 1] >> (4 - 4 * (index & 1))) & 15u);
        case 8: return row[index];
        default: return ((unsigned)row[index * 2] << 8) | row[index * 2 + 1];
    }
}

// Só o necessário para ícones de temas: não entrelaçado, profundidades 1..16 e
// tipos 0/2/3/4/6. Valida assinatura, CRC de cada bloco, limites de dimensão e
// o tamanho exato da imagem descomprimida antes de tocar nos píxeis.
inline bool pngDecode(const std::vector<unsigned char>& in, Image& out) {
    static const unsigned char signature[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
    if (in.size() < 8 || memcmp(in.data(), signature, 8) != 0) return false;
    size_t pos = 8;
    bool haveHeader = false, haveEnd = false;
    int w = 0, h = 0, bits = 0, color = -1, interlace = 0;
    std::vector<unsigned char> palette, trns, idat;
    while (!haveEnd) {
        if (pos + 12 > in.size()) return false;
        const size_t len = be32(&in[pos]);
        const unsigned char* type = &in[pos + 4];
        if (len > in.size() - pos - 12) return false;
        const unsigned char* data = &in[pos + 8];
        uLong crc = crc32(0L, Z_NULL, 0);
        crc = crc32(crc, type, 4);
        crc = crc32(crc, data, (uInt)len);
        if ((uint32_t)crc != be32(data + len)) return false;
        if (!memcmp(type, "IHDR", 4)) {
            if (haveHeader || len != 13) return false;
            w = (int)be32(data); h = (int)be32(data + 4);
            bits = data[8]; color = data[9];
            if (data[10] != 0 || data[11] != 0) return false;   // compressão/filtro
            interlace = data[12];
            haveHeader = true;
        } else if (!memcmp(type, "PLTE", 4)) {
            if (!haveHeader || len == 0 || len % 3 != 0 || len > 256 * 3) return false;
            palette.assign(data, data + len);
        } else if (!memcmp(type, "tRNS", 4)) {
            if (!haveHeader || len > 256) return false;
            trns.assign(data, data + len);
        } else if (!memcmp(type, "IDAT", 4)) {
            if (!haveHeader || idat.size() + len > kPngMaxBytes) return false;
            idat.insert(idat.end(), data, data + len);
        } else if (!memcmp(type, "IEND", 4)) {
            if (len != 0) return false;
            haveEnd = true;
        } else if (!(type[0] & 0x20)) {
            return false;   // bloco crítico desconhecido
        }
        pos += 12 + len;
    }
    if (!haveHeader || interlace != 0 || idat.empty()) return false;
    if (w < 1 || h < 1 || w > kIconSourceMax || h > kIconSourceMax ||
        (size_t)w * (size_t)h > kIconPixelMax) return false;
    int channels = 0;
    bool depthOk = false;
    switch (color) {
        case 0: channels = 1; depthOk = bits == 1 || bits == 2 || bits == 4 || bits == 8 || bits == 16; break;
        case 3: channels = 1; depthOk = bits == 1 || bits == 2 || bits == 4 || bits == 8; break;
        case 2: channels = 3; depthOk = bits == 8 || bits == 16; break;
        case 4: channels = 2; depthOk = bits == 8 || bits == 16; break;
        case 6: channels = 4; depthOk = bits == 8 || bits == 16; break;
        default: return false;
    }
    if (!depthOk) return false;
    if (color == 3 && palette.empty()) return false;
    const size_t rowBytes = ((size_t)w * (size_t)channels * (size_t)bits + 7) / 8;
    const size_t expected = (rowBytes + 1) * (size_t)h;
    if (expected > kPngRawMax) return false;
    std::vector<unsigned char> raw(expected);
    uLongf produced = (uLongf)expected;
    if (uncompress(raw.data(), &produced, idat.data(), (uLong)idat.size()) != Z_OK) return false;
    if ((size_t)produced != expected) return false;

    const size_t bpp = std::max<size_t>(1, ((size_t)channels * (size_t)bits + 7) / 8);
    std::vector<unsigned char> cur(rowBytes), prev(rowBytes, 0);
    out.w = w; out.h = h;
    out.px.assign((size_t)w * (size_t)h, 0);
    size_t at = 0;
    for (int y = 0; y < h; ++y) {
        const unsigned filter = raw[at++];
        if (at + rowBytes > raw.size()) return false;
        memcpy(cur.data(), &raw[at], rowBytes);
        at += rowBytes;
        for (size_t i = 0; i < rowBytes; ++i) {
            const unsigned char a = i >= bpp ? cur[i - bpp] : 0;
            const unsigned char b = prev[i];
            const unsigned char c = i >= bpp ? prev[i - bpp] : 0;
            switch (filter) {
                case 0: break;
                case 1: cur[i] = (unsigned char)(cur[i] + a); break;
                case 2: cur[i] = (unsigned char)(cur[i] + b); break;
                case 3: cur[i] = (unsigned char)(cur[i] + ((a + b) >> 1)); break;
                case 4: {
                    int pa = (int)b - (int)c, pb = (int)a - (int)c, pc = pa + pb;
                    pa = pa < 0 ? -pa : pa;
                    pb = pb < 0 ? -pb : pb;
                    pc = pc < 0 ? -pc : pc;
                    const unsigned char pr = (pa <= pb && pa <= pc) ? a : (pb <= pc ? b : c);
                    cur[i] = (unsigned char)(cur[i] + pr);
                    break;
                }
                default: return false;
            }
        }
        prev.swap(cur);
        for (int x = 0; x < w; ++x) {
            uint32_t r = 0, g = 0, b = 0, al = 255;
            const unsigned s0 = sampleBits(prev.data(), bits, (size_t)x * (size_t)channels);
            if (color == 3) {
                if ((size_t)s0 * 3 + 2 >= palette.size()) return false;
                r = palette[(size_t)s0 * 3];
                g = palette[(size_t)s0 * 3 + 1];
                b = palette[(size_t)s0 * 3 + 2];
                al = (size_t)s0 < trns.size() ? trns[s0] : 255;
            } else if (color == 0) {
                const unsigned v = bits == 8 ? s0 : (bits < 8 ? s0 * 255u / ((1u << bits) - 1u) : s0 >> 8);
                r = g = b = v;
                if (trns.size() >= 2) {
                    const unsigned t = ((unsigned)trns[0] << 8) | trns[1];
                    if (s0 == t) al = 0;
                }
            } else if (color == 2) {
                const unsigned s1 = sampleBits(prev.data(), bits, (size_t)x * 3 + 1);
                const unsigned s2 = sampleBits(prev.data(), bits, (size_t)x * 3 + 2);
                const unsigned shr = bits == 16 ? 8 : 0;
                r = s0 >> shr; g = s1 >> shr; b = s2 >> shr;
                if (trns.size() >= 6) {
                    const unsigned t0 = ((unsigned)trns[0] << 8) | trns[1];
                    const unsigned t1 = ((unsigned)trns[2] << 8) | trns[3];
                    const unsigned t2 = ((unsigned)trns[4] << 8) | trns[5];
                    if (s0 == t0 && s1 == t1 && s2 == t2) al = 0;
                }
            } else if (color == 4) {
                const unsigned s1 = sampleBits(prev.data(), bits, (size_t)x * 2 + 1);
                const unsigned v = bits == 8 ? s0 : s0 >> 8;
                r = g = b = v;
                al = bits == 8 ? s1 : s1 >> 8;
            } else {
                const unsigned s1 = sampleBits(prev.data(), bits, (size_t)x * 4 + 1);
                const unsigned s2 = sampleBits(prev.data(), bits, (size_t)x * 4 + 2);
                const unsigned s3 = sampleBits(prev.data(), bits, (size_t)x * 4 + 3);
                const unsigned shr = bits == 16 ? 8 : 0;
                r = s0 >> shr; g = s1 >> shr; b = s2 >> shr;
                al = bits == 8 ? s3 : s3 >> 8;
            }
            out.px[(size_t)y * w + x] = (al << 24) | (r << 16) | (g << 8) | b;
        }
    }
    return out.ok();
}

// ---- XPM ----
// O ícone do xterm (Icon=xterm-color_48x48) só existe em XPM em
// /usr/share/pixmaps. É um formato de texto: descodificá-lo aqui evita
// acrescentar libXpm à barra.
inline bool xpmString(const std::string& text, size_t& at, std::string& out) {
    if (at >= text.size() || text[at] != '"') return false;
    ++at;
    out.clear();
    while (at < text.size() && text[at] != '"') {
        if (text[at] == '\\' && at + 1 < text.size()) ++at;
        out += text[at++];
    }
    if (at >= text.size()) return false;
    ++at;
    return true;
}
inline void xpmSkipNoise(const std::string& text, size_t& at) {
    for (;;) {
        while (at < text.size() && isspace((unsigned char)text[at])) ++at;
        if (at >= text.size()) return;
        if (text[at] == '/' && at + 1 < text.size() &&
            (text[at + 1] == '*' || text[at + 1] == '/')) {
            const size_t end = text[at + 1] == '*' ? text.find("*/", at + 2)
                                                   : text.find('\n', at);
            at = end == std::string::npos ? text.size()
                                          : end + (text[at + 1] == '*' ? 2 : 1);
            continue;
        }
        if (text[at] == '#') {   // directiva de pré-processador
            const size_t end = text.find('\n', at);
            at = end == std::string::npos ? text.size() : end + 1;
            continue;
        }
        return;
    }
}
// Salta comentários/directivas e devolve a próxima string C do XPM (as
// declarações `static char *x[] = {` ficam entre a primeira e a segunda).
inline bool xpmNext(const std::string& text, size_t& at, std::string& out) {
    xpmSkipNoise(text, at);
    const size_t quote = text.find('"', at);
    if (quote == std::string::npos) return false;
    at = quote;
    return xpmString(text, at, out);
}
inline uint32_t xpmColor(const std::string& spec) {
    if (spec.empty()) return 0xff000000u;
    if (spec == "None" || spec == "none") return 0x00000000u;
    if (spec[0] == '#') {
        const std::string digits = spec.substr(1);
        const size_t n = digits.size();
        if (n != 3 && n != 6 && n != 9 && n != 12) return 0xff000000u;
        const size_t per = n / 3;
        unsigned long value[3] = {0, 0, 0};
        for (size_t k = 0; k < 3; ++k)
            for (size_t i = 0; i < per; ++i) {
                const int d = hexDigit(digits[k * per + i]);
                if (d < 0) return 0xff000000u;
                value[k] = value[k] * 16 + (unsigned long)d;
            }
        unsigned long part[3];
        for (size_t k = 0; k < 3; ++k) {
            if (per == 1) part[k] = value[k] * 255ul / 15ul;
            else if (per == 2) part[k] = value[k];
            else if (per == 3) part[k] = value[k] >> 4;
            else part[k] = value[k] >> 8;
        }
        return 0xff000000u | (uint32_t)(part[0] << 16) | (uint32_t)(part[1] << 8) |
               (uint32_t)part[2];
    }
    // Nome X11 ("white", "grey40"): resolvido pelo servidor, como o hexColor.
    XColor parsed{};
    if (gColorDisplay && XParseColor(gColorDisplay, DefaultColormap(gColorDisplay, DefaultScreen(gColorDisplay)),
                                     spec.c_str(), &parsed))
        return 0xff000000u | ((uint32_t)(parsed.red >> 8) << 16) |
               ((uint32_t)(parsed.green >> 8) << 8) | (uint32_t)(parsed.blue >> 8);
    return 0xff000000u;
}
inline bool xpmDecode(const std::string& text, Image& out) {
    size_t at = 0;
    std::string token;
    if (!xpmNext(text, at, token)) return false;
    int w = 0, h = 0, colors = 0, cpp = 0;
    if (sscanf(token.c_str(), "%d %d %d %d", &w, &h, &colors, &cpp) != 4) return false;
    if (w < 1 || h < 1 || w > kIconSourceMax || h > kIconSourceMax ||
        (size_t)w * (size_t)h > kIconPixelMax) return false;
    if (colors < 1 || colors > 8192 || cpp < 1 || cpp > 16) return false;
    std::map<std::string, uint32_t> table;
    for (int n = 0; n < colors; ++n) {
        if (!xpmNext(text, at, token)) return false;
        if ((int)token.size() < cpp) return false;
        const std::string symbol = token.substr(0, (size_t)cpp);
        uint32_t value = 0xff000000u;
        bool defined = false;
        size_t c = (size_t)cpp;
        while (c < token.size()) {
            while (c < token.size() && isspace((unsigned char)token[c])) ++c;
            if (c >= token.size()) break;
            size_t e = c;
            while (e < token.size() && !isspace((unsigned char)token[e])) ++e;
            const std::string key = token.substr(c, e - c);
            c = e;
            const bool isColor = key == "c" || key == "C";
            const bool known = isColor || key == "m" || key == "g" || key == "g4" ||
                               key == "s" || key == "s4";
            if (!known) continue;
            while (c < token.size() && isspace((unsigned char)token[c])) ++c;
            size_t e2 = c;
            while (e2 < token.size() && !isspace((unsigned char)token[e2])) ++e2;
            const std::string spec = token.substr(c, e2 - c);
            c = e2;
            if (isColor && !spec.empty()) { value = xpmColor(spec); defined = true; }
        }
        if (!defined) return false;
        table[symbol] = value;
    }
    out.w = w; out.h = h;
    out.px.assign((size_t)w * (size_t)h, 0);
    for (int y = 0; y < h; ++y) {
        std::string row;
        while ((int)row.size() < w * cpp) {
            if (!xpmNext(text, at, token)) return false;
            row += token;
        }
        for (int x = 0; x < w; ++x) {
            const auto it = table.find(row.substr((size_t)x * (size_t)cpp, (size_t)cpp));
            if (it == table.end()) return false;
            out.px[(size_t)y * w + x] = it->second;
        }
    }
    return out.ok();
}

// ---- imagem a partir de um ficheiro ----
inline bool loadImageFile(const std::string& path, Image& out) {
    const size_t dot = path.find_last_of('.');
    const std::string ext = dot == std::string::npos ? "" : lower(path.substr(dot));
    std::vector<unsigned char> data;
    if (ext == ".png") {
        if (!readFile(path, data, kPngMaxBytes)) return false;
        return pngDecode(data, out);
    }
    if (ext == ".xpm") {
        if (!readFile(path, data, kXpmMaxBytes)) return false;
        return xpmDecode(std::string(data.begin(), data.end()), out);
    }
    return false;   // .svg e outros: sem descodificador, cai no substituto
}

// ---- escala ----
// Escala preservando a proporção, com alfa pré-multiplicado: a média é feita
// sobre a cor já multiplicada pelo alfa, senão as bordas transparentes
// escureceriam o ícone. Serve para reduzir (filtro de área) e para aumentar.
inline Image fitToBox(const Image& src, int box) {
    Image out;
    if (!src.ok() || box <= 0) return out;
    const double scale = std::min((double)box / src.w, (double)box / src.h);
    int dw = (int)(src.w * scale + 0.5), dh = (int)(src.h * scale + 0.5);
    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;
    if (dw > box) dw = box;
    if (dh > box) dh = box;
    out.w = dw; out.h = dh;
    out.px.assign((size_t)dw * (size_t)dh, 0);
    const double sx = (double)src.w / dw, sy = (double)src.h / dh;
    for (int y = 0; y < dh; ++y) {
        const double y0 = y * sy, y1 = y0 + sy;
        const int j0 = std::max(0, (int)std::floor(y0));
        const int j1 = std::min(src.h - 1, (int)std::ceil(y1) - 1);
        for (int x = 0; x < dw; ++x) {
            const double x0 = x * sx, x1 = x0 + sx;
            const int i0 = std::max(0, (int)std::floor(x0));
            const int i1 = std::min(src.w - 1, (int)std::ceil(x1) - 1);
            double ar = 0, ag = 0, ab = 0, aa = 0, weight = 0;
            for (int j = j0; j <= j1; ++j) {
                const double cy = std::min(y1, (double)(j + 1)) - std::max(y0, (double)j);
                if (cy <= 0) continue;
                for (int i = i0; i <= i1; ++i) {
                    const double cx = std::min(x1, (double)(i + 1)) - std::max(x0, (double)i);
                    if (cx <= 0) continue;
                    const uint32_t p = src.px[(size_t)j * src.w + i];
                    const double alpha = (double)(p >> 24) / 255.0;
                    const double wgt = cx * cy;
                    ar += wgt * alpha * (double)((p >> 16) & 0xffu);
                    ag += wgt * alpha * (double)((p >> 8) & 0xffu);
                    ab += wgt * alpha * (double)(p & 0xffu);
                    aa += wgt * alpha;
                    weight += wgt;
                }
            }
            if (weight <= 0) continue;
            const double alpha = aa / weight;
            double r = 0, g = 0, b = 0;
            if (aa > 1e-6) { r = ar / aa; g = ag / aa; b = ab / aa; }
            out.px[(size_t)y * dw + x] = ((uint32_t)(alpha * 255.0 + 0.5) << 24) |
                ((uint32_t)(std::clamp(r, 0.0, 255.0) + 0.5) << 16) |
                ((uint32_t)(std::clamp(g, 0.0, 255.0) + 0.5) << 8) |
                (uint32_t)(std::clamp(b, 0.0, 255.0) + 0.5);
        }
    }
    return out;
}

inline std::map<std::string, std::string> iconFileCache;   // nome -> caminho (só acertos)

// Temas por ordem: os do utilizador, o tema por omissão do sistema, o hicolor
// (tema de recurso do freedesktop) e por fim qualquer outro instalado.
inline void themeRoots(std::vector<std::string>& roots) {
    const char* home = getenv("HOME") ? getenv("HOME") : "";
    const char* xdg = getenv("XDG_DATA_HOME");
    const std::string dataHome = (xdg && *xdg) ? xdg : (std::string(home) + "/.local/share");
    const std::string bases[3] = {dataHome + "/icons", std::string(home) + "/.icons",
                                  "/usr/share/icons"};
    const char* preferred[6] = {"Adwaita", "AdwaitaLegacy", "Pop", "Cosmic", "default",
                                "hicolor"};
    for (const std::string& base : bases)
        for (const char* theme : preferred) {
            const std::string path = base + "/" + theme;
            if (access(path.c_str(), R_OK) == 0 &&
                std::find(roots.begin(), roots.end(), path) == roots.end())
                roots.push_back(path);
        }
    for (const std::string& base : bases) {
        DIR* d = opendir(base.c_str());
        if (!d) continue;
        std::vector<std::string> names;
        struct dirent* ent;
        while ((ent = readdir(d)))
            if (ent->d_name[0] != '.') names.push_back(ent->d_name);
        closedir(d);
        std::sort(names.begin(), names.end());
        for (const std::string& name : names) {
            const std::string path = base + "/" + name;
            if (access(path.c_str(), R_OK) == 0 &&
                std::find(roots.begin(), roots.end(), path) == roots.end())
                roots.push_back(path);
        }
    }
}
inline std::vector<std::pair<int, std::string>> sizeDirs(const std::string& root) {
    std::vector<std::pair<int, std::string>> out;
    DIR* d = opendir(root.c_str());
    if (!d) return out;
    struct dirent* ent;
    while ((ent = readdir(d))) {
        int w = 0, h = 0;
        const std::string name = ent->d_name;
        if (sscanf(name.c_str(), "%dx%d", &w, &h) != 2 || w != h || w <= 0) continue;
        if (name != std::to_string(w) + "x" + std::to_string(h)) continue;  // exclui 48x48@2
        out.push_back({w, name});
    }
    closedir(d);
    return out;
}
inline std::string redVelvetIcon(const std::string& executable) {
    const auto name = executable.substr(executable.find_last_of('/') + 1);
    if (name == "l3afpad") return "nigor-notes";
    if (name == "xterm" || name == "nigor-terminal") return "nigor-terminal";
    if (name == "chromium" || name == "chromium-browser" || name == "firefox" ||
        name == "google-chrome-stable" || name == "brave") return "nigor-browser";
    if (name == "nigor-files" || name == "nigor-appcenter" || name == "nigor-monitor" ||
        name == "nigor-calculator" || name == "nigor-settings" || name == "nigor-browser" ||
        name == "nigor-security-center") return name;
    return {};
}

inline std::string redVelvetIconFile(const std::string& name, int size) {
    if (name.empty()) return {};
    const char* local = getenv("NIGOR_LOCAL");
    const std::string root = (local && *local ? local : "/nigor");
    constexpr int sizes[] = {16, 20, 24, 32, 48, 64, 128, 256};
    for (const int candidate : sizes) {
        if (candidate < size && candidate != 256) continue;
        const auto dimensions = std::to_string(candidate) + "x" + std::to_string(candidate);
        const std::string path = root + "/share/icons/hicolor/" + dimensions + "/apps/" + name + ".png";
        if (fileExists(path)) return path;
    }
    return {};
}

// Nome -> ficheiro. Procura primeiro o tamanho mais próximo do alvo (de
// preferência não menor que ele) no contexto de aplicações de cada tema.
inline std::string iconFileForName(const std::string& name, int targetPx) {
    if (name.empty()) return "";
    const auto cacheKey = name + "@" + std::to_string(targetPx);
    const auto cached = iconFileCache.find(cacheKey);
    if (cached != iconFileCache.end()) return cached->second;
    static const char* kExt[2] = {".png", ".xpm"};
    std::string found;
    if (name.starts_with("nigor-") && name.find('/') == std::string::npos)
        found = redVelvetIconFile(name, targetPx);
    if (!found.empty()) { iconFileCache[cacheKey] = found; return found; }
    if (name.find('/') != std::string::npos) {
        for (const char* ext : kExt)
            if (fileExists(name + ext)) { found = name + ext; break; }
        if (found.empty() && fileExists(name)) found = name;
    } else {
        std::vector<std::string> roots;
        themeRoots(roots);
        const char* kCtx[3] = {"apps", "legacy", ""};
        for (const std::string& root : roots) {
            auto dirs = sizeDirs(root);
            std::sort(dirs.begin(), dirs.end(),
                      [targetPx](const std::pair<int, std::string>& a,
                                 const std::pair<int, std::string>& b) {
                          const bool fitsA = a.first >= targetPx, fitsB = b.first >= targetPx;
                          if (fitsA != fitsB) return fitsA;
                          return fitsA ? a.first < b.first : a.first > b.first;
                      });
            for (const auto& dir : dirs) {
                for (const char* ctx : kCtx) {
                    const std::string base = *ctx ? root + "/" + dir.second + "/" + ctx + "/"
                                                  : root + "/" + dir.second + "/";
                    for (const char* ext : kExt)
                        if (fileExists(base + name + ext)) { found = base + name + ext; break; }
                    if (!found.empty()) break;
                }
                if (!found.empty()) break;
            }
            if (found.empty())
                for (const char* ext : kExt)
                    if (fileExists(root + "/" + name + ext)) {
                        found = root + "/" + name + ext;
                        break;
                    }
            if (!found.empty()) break;
        }
        if (found.empty()) {
            const char* home = getenv("HOME") ? getenv("HOME") : "";
            const std::string dirs[2] = {"/usr/share/pixmaps",
                                         std::string(home) + "/.local/share/pixmaps"};
            for (const std::string& dir : dirs) {
                for (const char* ext : kExt)
                    if (fileExists(dir + "/" + name + ext)) {
                        found = dir + "/" + name + ext;
                        break;
                    }
                if (!found.empty()) break;
            }
        }
    }
    if (!found.empty()) iconFileCache[cacheKey] = found;
    return found;
}

}  // namespace nigor_icon

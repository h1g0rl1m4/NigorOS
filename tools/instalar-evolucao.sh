#!/bin/sh
# Instala em /nigor a evolução de 2/12 (tarde). Corre com sudo, depois de `make OUT=build check`.
#   binários: barra (capa do álbum, anterior), menu (Index), definições, Ficheiros, Centro de Aplicações
#   scripts: nigor-index (índice da pesquisa), nigor-exe (aplicações Windows)
#   configuração: settings.conf ([index] exclude)
#   atalhos: Ficheiros, Centro de Aplicações, nigor-exe em /usr/local/share/applications
# Guarda a versão anterior em <ficheiro>.pre-evolucao (só na 1.ª vez).
# Reverter: sudo tools/reverter-evolucao.sh
# Depois, sem sudo: tools/aplicar-sessao.sh (reinicia a barra) e, para as pastas e os .exe
# abrirem com os programas novos: tools/aplicar-associacoes.sh
set -eu
[ "$(id -u)" = 0 ] || { echo "corre com sudo" >&2; exit 1; }
RAIZ=$(cd "$(dirname "$0")/.." && pwd)
guarda() { [ -e "$1.pre-evolucao" ] || [ ! -e "$1" ] || cp -a "$1" "$1.pre-evolucao"; }
BINS="bar menu settings files appcenter"
for c in $BINS; do
    [ -x "$RAIZ/build/nigor-$c" ] || { echo "falta build/nigor-$c (make OUT=build)" >&2; exit 1; }
done
for c in $BINS; do
    guarda "/nigor/bin/nigor-$c"
    install -m 755 "$RAIZ/build/nigor-$c" "/nigor/bin/nigor-$c"
done
for s in nigor-index nigor-exe; do
    guarda "/nigor/bin/$s"
    install -m 755 "$RAIZ/bin/$s" "/nigor/bin/$s"
done
guarda /nigor/etc/nigor/settings.conf
install -m 644 "$RAIZ/etc/nigor/settings.conf" /nigor/etc/nigor/settings.conf
# pcmanfm.desktop com NoDisplay: o Ficheiros é o gestor de ficheiros; o PCManFM sai do menu.
for a in nigor-files nigor-appcenter nigor-exe pcmanfm; do
    install -D -m 644 "$RAIZ/share/applications/$a.desktop" "/usr/local/share/applications/$a.desktop"
done
guarda /nigor/etc/nigor/shortcuts.conf
install -m 644 "$RAIZ/etc/nigor/shortcuts.conf" /nigor/etc/nigor/shortcuts.conf   # Super+E -> Ficheiros
command -v update-desktop-database >/dev/null && update-desktop-database /usr/local/share/applications || true
# Fontes, para /nigor poder recompilar.
for d in bar menu settings files appcenter ui; do
    mkdir -p "/nigor/src/$d"
    for f in "$RAIZ/src/$d"/*; do
        [ -f "$f" ] || continue
        guarda "/nigor/src/$d/$(basename "$f")"
        install -m 644 "$f" "/nigor/src/$d/$(basename "$f")"
    done
done
guarda /nigor/Makefile
install -m 644 "$RAIZ/Makefile" /nigor/Makefile
chown -R root:root /nigor/src /nigor/Makefile
echo "instalado. Anterior em *.pre-evolucao."
echo "Agora, sem sudo: $RAIZ/tools/aplicar-sessao.sh && $RAIZ/tools/aplicar-associacoes.sh"

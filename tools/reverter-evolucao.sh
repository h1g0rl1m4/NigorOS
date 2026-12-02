#!/bin/sh
# Desfaz tools/instalar-evolucao.sh: repõe cada *.pre-evolucao; tira o que não existia antes.
#   sudo tools/reverter-evolucao.sh
# As associações do utilizador (pastas, .exe) desfazem-se com: tools/aplicar-associacoes.sh --reverter
set -eu
[ "$(id -u)" = 0 ] || { echo "corre com sudo" >&2; exit 1; }
for f in /nigor/bin/nigor-bar /nigor/bin/nigor-menu /nigor/bin/nigor-settings /nigor/bin/nigor-files \
         /nigor/bin/nigor-appcenter /nigor/bin/nigor-index /nigor/bin/nigor-exe /nigor/etc/nigor/settings.conf /nigor/etc/nigor/shortcuts.conf /nigor/Makefile; do
    if [ -e "$f.pre-evolucao" ]; then cp -a "$f.pre-evolucao" "$f" && echo "reposto $f"
    elif [ -e "$f" ]; then case "$f" in */nigor-files|*/nigor-appcenter|*/nigor-index|*/nigor-exe) mv "$f" "$f.removido" && echo "retirado $f" ;; esac
    fi
done
for a in nigor-files nigor-appcenter nigor-exe pcmanfm; do
    [ -e "/usr/local/share/applications/$a.desktop" ] && mv "/usr/local/share/applications/$a.desktop" "/nigor/bin/$a.desktop.removido"
done
command -v update-desktop-database >/dev/null && update-desktop-database /usr/local/share/applications || true
echo "revertido. Sem sudo: tools/aplicar-sessao.sh"

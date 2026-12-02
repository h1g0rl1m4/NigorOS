#!/bin/sh
# Instala as fases 8-11 (vidro, barra, menu, Activity Bar). Corre com sudo.
# Guarda a versão anterior ao vidro em .pre-vidro (só na primeira vez). Não toca em /nigor/src: o
# /nigor/src/bar/taskbar.cpp vivo tem alterações que não estão no repositório.
# Reverter: sudo tools/reverter-vidro.sh
set -eu
RAIZ=$(cd "$(dirname "$0")/.." && pwd)
for c in bar menu settings; do
    [ -x "$RAIZ/build/nigor-$c" ] || { echo "falta build/nigor-$c (make OUT=build)" >&2; exit 1; }
done
for c in bar menu settings; do
    [ -e "/nigor/bin/nigor-$c.pre-vidro" ] || cp -a "/nigor/bin/nigor-$c" "/nigor/bin/nigor-$c.pre-vidro"
    install -m 755 "$RAIZ/build/nigor-$c" "/nigor/bin/nigor-$c"
done
for f in picom.conf settings.conf; do
    [ -e "/nigor/etc/nigor/$f.pre-vidro" ] || cp -a "/nigor/etc/nigor/$f" "/nigor/etc/nigor/$f.pre-vidro"
    install -m 644 "$RAIZ/etc/nigor/$f" "/nigor/etc/nigor/$f"
done
# O picom relê a configuração (SIGUSR1); a barra e o menu novos entram no próximo login.
pkill -USR1 -x picom || true
echo "instalado. Anterior ao vidro em *.pre-vidro. Barra nova no próximo login."

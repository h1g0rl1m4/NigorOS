#!/bin/sh
# Fase «como o Windows»: Snap de janelas, painel do relógio (controlos rápidos, histórico de
# notificações, calendário), ecrã de bloqueio, Bloquear/Suspender no menu.
# Corre com sudo, depois de `make OUT=build check`.
#   sudo tools/instalar-fase-windows.sh
# Cópias: /nigor/bin/<nome>.pre-windows e /nigor/etc/nigor/shortcuts.conf.pre-windows.
# Reverter: sudo tools/reverter-fase-windows.sh
set -eu
RAIZ=$(cd "$(dirname "$0")/.." && pwd)
guardar() { [ ! -e "$1" ] || [ -e "$1.pre-windows" ] || cp -a "$1" "$1.pre-windows"; }
for c in wm bar menu notify lock; do
    guardar "/nigor/bin/nigor-$c"
    "$RAIZ/tools/instalar.sh" "$c"
done
guardar /nigor/etc/nigor/shortcuts.conf
install -m 644 "$RAIZ/etc/nigor/shortcuts.conf" /nigor/etc/nigor/shortcuts.conf
install -m 644 "$RAIZ/etc/pam.d/nigor-lock" /etc/pam.d/nigor-lock
# Atalhos novos já (Super+setas, Super+L); o WM novo entra no próximo login.
pkill -HUP -x nigor-hotkeys || true
echo "instalado. O Snap e a barra novos entram no próximo login; o painel do relógio também."

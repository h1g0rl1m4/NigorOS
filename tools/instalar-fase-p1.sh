#!/bin/sh
# Fase P1: pesquisa global no menu, histórico da área de transferência (Super+V), Definições
# novas (Som, Rede, Bluetooth, Contas, Aplicações/Abrir com, Atualizações), Ctrl+Shift+Esc → CyberSafe.
# Corre com sudo, depois de `make OUT=build check`.
#   sudo tools/instalar-fase-p1.sh       Reverter: sudo tools/reverter-fase-p1.sh
set -eu
RAIZ=$(cd "$(dirname "$0")/.." && pwd)
guardar() { [ ! -e "$1" ] || [ -e "$1.pre-p1" ] || cp -a "$1" "$1.pre-p1"; }
for c in menu settings clip; do
    guardar "/nigor/bin/nigor-$c"
    "$RAIZ/tools/instalar.sh" "$c"
done
for s in nigor-session-start nigor-apps nigor-apps-atualizar; do
    guardar "/nigor/bin/$s"
    install -m 755 "$RAIZ/bin/$s" "/nigor/bin/$s"
done
guardar /nigor/etc/nigor/shortcuts.conf
install -m 644 "$RAIZ/etc/nigor/shortcuts.conf" /nigor/etc/nigor/shortcuts.conf
pkill -HUP -x nigor-hotkeys || true
echo "instalado. Para o Super+V já nesta sessão: /nigor/bin/nigor-clip &"

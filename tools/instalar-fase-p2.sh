#!/bin/sh
# Fase P2: acessibilidade (alto contraste, letra até 20, teclado no ecrã) e widgets do ambiente
# de trabalho. Os componentes que mostram texto são recompilados com o tema de contraste.
# Corre com sudo, depois de `make OUT=build check`.
#   sudo tools/instalar-fase-p2.sh      Reverter: sudo tools/reverter-fase-p2.sh
set -eu
RAIZ=$(cd "$(dirname "$0")/.." && pwd)
guardar() { [ ! -e "$1" ] || [ -e "$1.pre-p2" ] || cp -a "$1" "$1.pre-p2"; }
for c in wm desktop switcher bar settings menu notify lock clip osd toast tray display security security-center teclado widgets; do
    guardar "/nigor/bin/nigor-$c"
    "$RAIZ/tools/instalar.sh" "$c"
done
for f in bin/nigor-session-start etc/nigor/shortcuts.conf etc/nigor/settings.conf; do
    guardar "/nigor/$f"
    install -m "$( [ "${f%%/*}" = bin ] && echo 755 || echo 644)" "$RAIZ/$f" "/nigor/$f"
done
pkill -HUP -x nigor-hotkeys || true
echo "instalado. Widgets já nesta sessão: /nigor/bin/nigor-widgets &"

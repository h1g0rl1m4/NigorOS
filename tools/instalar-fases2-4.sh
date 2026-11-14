#!/bin/sh
# Instala as Fases 2 a 4: barra (grupos, seta, áreas), bandeja, gestor de janelas
# (áreas, Super+D), Alt+Tab e vista geral, Definições e modos do segundo ecrã.
# Corre com sudo. Binários anteriores em .pre-redesign; scripts e configuração
# anteriores em .pre-fase2. Entra em uso no próximo login.
# Reverter só esta instalação (por exemplo o WM, a partir do TTY com Ctrl+Alt+F2):
#   sudo cp -a /nigor/bin/nigor-wm.pre-fase2 /nigor/bin/nigor-wm
set -eu
RAIZ=$(cd "$(dirname "$0")/.." && pwd)
for c in bar wm switcher settings; do cp -a "/nigor/bin/nigor-$c" "/nigor/bin/nigor-$c.pre-fase2"; done
for c in bar wm switcher settings tray display; do "$RAIZ/tools/instalar.sh" "$c"; done
install -b -S .pre-fase2 -m 755 "$RAIZ/bin/nigor-session-start" /nigor/bin/nigor-session-start
install -b -S .pre-fase2 -m 644 "$RAIZ/etc/nigor/shortcuts.conf" /nigor/etc/nigor/shortcuts.conf
install -b -S .pre-fase2 -m 644 "$RAIZ/etc/nigor/settings.conf" /nigor/etc/nigor/settings.conf
echo "Fases 2 a 4 instaladas."

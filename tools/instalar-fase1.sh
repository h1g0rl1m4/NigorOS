#!/bin/sh
# Instala a Fase 1 das novas funcionalidades. Corre com sudo.
# Binários: wobbly, switcher, settings e o aviso novo (anteriores em .pre-redesign).
# Ficheiros: nigor-theme-sync e settings.conf do sistema (anteriores em .pre-fase1)
# e a configuração do touchpad (nova, em /etc/X11/xorg.conf.d/).
set -eu
RAIZ=$(cd "$(dirname "$0")/.." && pwd)
for c in wobbly switcher settings toast; do "$RAIZ/tools/instalar.sh" "$c"; done
install -b -S .pre-fase1 -m 755 "$RAIZ/bin/nigor-theme-sync" /nigor/bin/nigor-theme-sync
install -b -S .pre-fase1 -m 644 "$RAIZ/etc/nigor/settings.conf" /nigor/etc/nigor/settings.conf
install -D -m 644 "$RAIZ/etc/X11/xorg.conf.d/30-nigor-touchpad.conf" /etc/X11/xorg.conf.d/30-nigor-touchpad.conf
echo "Fase 1 instalada."

#!/bin/sh
# Desfaz tools/instalar-fase-p2.sh (repõe as cópias .pre-p2). Corre com sudo.
set -eu
for A in /nigor/bin/nigor-* /nigor/etc/nigor/shortcuts.conf /nigor/etc/nigor/settings.conf; do
    case "$A" in *.pre-*|*.removido|*~) continue ;; esac
    if [ -e "$A.pre-p2" ]; then cp -a "$A.pre-p2" "$A" && echo "reposto: $A"; fi
done
for n in nigor-teclado nigor-widgets; do
    A=/nigor/bin/$n; [ -e "$A" ] && [ ! -e "$A.pre-p2" ] && mv "$A" "$A.removido"
done
pkill -HUP -x nigor-hotkeys || true
echo "Revertido."

#!/bin/sh
# Desfaz tools/instalar-fase-p1.sh (repõe as cópias .pre-p1). Corre com sudo.
set -eu
for A in /nigor/bin/nigor-menu /nigor/bin/nigor-settings /nigor/bin/nigor-session-start /nigor/etc/nigor/shortcuts.conf; do
    [ -e "$A.pre-p1" ] && cp -a "$A.pre-p1" "$A" && echo "reposto: $A"
done
for n in nigor-clip nigor-apps nigor-apps-atualizar; do
    A=/nigor/bin/$n
    if [ -e "$A.pre-p1" ]; then cp -a "$A.pre-p1" "$A"; elif [ -e "$A" ]; then mv "$A" "$A.removido"; fi
done
pkill -HUP -x nigor-hotkeys || true
echo "Revertido."

#!/bin/sh
# Desfaz tools/instalar-fase-windows.sh (repõe as cópias .pre-windows). Corre com sudo.
set -eu
for A in /nigor/bin/nigor-wm /nigor/bin/nigor-bar /nigor/bin/nigor-menu /nigor/bin/nigor-notify \
         /nigor/etc/nigor/shortcuts.conf; do
    [ -e "$A.pre-windows" ] && cp -a "$A.pre-windows" "$A" && echo "reposto: $A"
done
[ -e /nigor/bin/nigor-lock ] && [ ! -e /nigor/bin/nigor-lock.pre-windows ] && mv /nigor/bin/nigor-lock /nigor/bin/nigor-lock.removido
rm -f /etc/pam.d/nigor-lock
pkill -HUP -x nigor-hotkeys || true
echo "Revertido. Entra em uso no próximo login."

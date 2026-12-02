#!/bin/sh
# Repõe o que tools/instalar-vidro.sh substituiu. Corre com sudo.
set -eu
for c in bar menu settings; do cp -a "/nigor/bin/nigor-$c.pre-vidro" "/nigor/bin/nigor-$c"; done
for f in picom.conf settings.conf; do cp -a "/nigor/etc/nigor/$f.pre-vidro" "/nigor/etc/nigor/$f"; done
echo "revertido. Entra em uso no próximo login."

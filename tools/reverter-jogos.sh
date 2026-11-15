#!/bin/sh
# Desfaz tools/instalar-jogos.sh. Corre com sudo.
set -eu
for c in wm bar session-start; do
    A=/nigor/bin/nigor-$c
    if [ -e "$A.pre-jogos" ]; then cp -a "$A.pre-jogos" "$A"; echo "reposto: $A"; fi
done
if [ -e /nigor/etc/nigor/picom.conf ]; then mv /nigor/etc/nigor/picom.conf /nigor/etc/nigor/picom.conf.removido; fi
echo "Revertido (vale no próximo login)."

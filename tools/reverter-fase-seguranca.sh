#!/bin/sh
# Desfaz tools/instalar-fase-seguranca.sh: repõe as cópias .pre-seguranca. Corre com sudo.
# O nigor-notify e o nigor-firewall, que não existiam antes, passam a .removido.
# Se a firewall foi ligada pelo Centro, desligue-a antes: sudo /nigor/bin/nigor-firewall desativar
set -eu
for n in nigor-bar nigor-security nigor-security-center nigor-menu nigor-settings nigor-notify \
         nigor-session-start nigor-firewall; do
    A=/nigor/bin/$n
    if [ -e "$A.pre-seguranca" ]; then cp -a "$A.pre-seguranca" "$A" && echo "reposto: $A"
    elif [ -e "$A" ] && { [ "$n" = nigor-notify ] || [ "$n" = nigor-firewall ]; }; then mv "$A" "$A.removido" && echo "retirado: $A"
    fi
done
echo "Revertido. Entra em uso no próximo login."

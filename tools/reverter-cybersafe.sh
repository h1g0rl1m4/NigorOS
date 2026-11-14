#!/bin/sh
# Desfaz tools/instalar-cybersafe.sh: repõe os binários .pre-cybersafe, retira o
# Centro de Segurança e a sua entrada .desktop. Corre com sudo.
set -eu
for c in bar security settings menu; do
    A=/nigor/bin/nigor-$c
    [ -e "$A.pre-cybersafe" ] && cp -a "$A.pre-cybersafe" "$A" && echo "reposto: $A"
done
[ -e /nigor/bin/nigor-security-center ] && mv /nigor/bin/nigor-security-center /nigor/bin/nigor-security-center.removido
[ -e /usr/local/share/applications/nigor-security-center.desktop ] && \
    mv /usr/local/share/applications/nigor-security-center.desktop /nigor/bin/nigor-security-center.desktop.removido
echo "Revertido. Entra em uso no próximo login."

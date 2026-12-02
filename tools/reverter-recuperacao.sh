#!/bin/sh
# Repõe o que tools/instalar-recuperacao.sh substituiu (ficheiros *.pre-recuperacao). Corre com sudo.
set -eu
find /nigor/bin /nigor/etc/nigor /nigor/src /nigor/Makefile.pre-recuperacao -name '*.pre-recuperacao' 2>/dev/null |
while read -r b; do cp -a "$b" "${b%.pre-recuperacao}"; echo "reposto: ${b%.pre-recuperacao}"; done
echo "revertido. O WM e o picom voltam ao anterior no próximo login."

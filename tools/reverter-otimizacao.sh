#!/bin/sh
# Desfaz tools/instalar-otimizacao.sh. Corre com sudo.
set -eu
for c in wobbly bar display session-start; do
    A=/nigor/bin/nigor-$c
    if [ -e "$A.pre-otimizacao" ]; then cp -a "$A.pre-otimizacao" "$A"; echo "reposto: $A"; fi
done
for f in /nigor/arquivo-morto/bin/*; do
    if [ -e "$f" ]; then mv "$f" /nigor/bin/; fi
done
if [ -d /nigor/arquivo-morto/src/wm-sync ]; then mv /nigor/arquivo-morto/src/wm-sync /nigor/src/; fi
echo "Revertido (a sessão usa-o no próximo login)."

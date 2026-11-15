#!/bin/sh
# Otimização de memória/CPU e limpeza de código morto. Corre com sudo depois de
# `make OUT=build check`. Guarda as versões atuais como *.pre-otimizacao e move o
# código morto para /nigor/arquivo-morto (nada é apagado).
#   Reverter: sudo tools/reverter-otimizacao.sh
set -eu
RAIZ=$(cd "$(dirname "$0")/.." && pwd)
for c in wobbly bar display session-start; do
    A=/nigor/bin/nigor-$c
    [ -e "$A.pre-otimizacao" ] || cp -a "$A" "$A.pre-otimizacao"
done
for c in wobbly bar display; do "$RAIZ/tools/instalar.sh" "$c"; done
install -m 755 "$RAIZ/bin/nigor-session-start" /nigor/bin/nigor-session-start
mkdir -p /nigor/arquivo-morto/bin /nigor/arquivo-morto/src
for f in nigor-init nigor-wm-sync nigor-brightness.backup-20261107-004015; do
    if [ -e "/nigor/bin/$f" ]; then mv "/nigor/bin/$f" /nigor/arquivo-morto/bin/; fi
done
if [ -d /nigor/src/wm-sync ]; then mv /nigor/src/wm-sync /nigor/arquivo-morto/src/; fi
echo "Instalado. O código morto está em /nigor/arquivo-morto."

#!/bin/sh
# Renderiza as maquetes HTML em PNG 2560×1440 (16:9) com o Chromium sem janela.
# uso: docs/conceito-red-velvet/renderizar.sh [ficheiro.html ...]   (sem argumentos: todas)
set -eu
D=$(cd "$(dirname "$0")" && pwd); R=$(cd "$D/../.." && pwd); OUT=$R/capturas/conceito-red-velvet
mkdir -p "$OUT"
[ $# -gt 0 ] || set -- "$D"/0*.html
for f in "$@"; do
    n=$(basename "$f" .html)
    chromium --headless=new --disable-gpu --hide-scrollbars --allow-file-access-from-files \
        --window-size=1920,1080 --force-device-scale-factor=1.3333334 --virtual-time-budget=6000 \
        --screenshot="$OUT/$n.png" "file://$D/$n.html" >/dev/null 2>&1
    echo "$OUT/$n.png"
done

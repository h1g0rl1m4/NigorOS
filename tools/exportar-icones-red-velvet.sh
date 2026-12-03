#!/bin/sh
set -eu
raiz=$(cd "$(dirname "$0")/.." && pwd)
tema=$raiz/share/icons/hicolor
for vetor in "$tema"/scalable/apps/nigor-*.svg; do
    nome=$(basename "$vetor" .svg)
    for lado in 16 20 24 32 48 64 128 256; do
        destino=$tema/${lado}x${lado}/apps
        mkdir -p "$destino"
        origem=$vetor
        if [ "$lado" -le 20 ] && [ -f "$tema/symbolic/apps/$nome-small.svg" ]; then
            origem=$tema/symbolic/apps/$nome-small.svg
        fi
        rsvg-convert -w "$lado" -h "$lado" "$origem" > "$destino/$nome.png"
    done
done

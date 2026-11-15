#!/bin/sh
# Otimização para jogos. Corre com sudo depois de `make OUT=build check`.
# Guarda as versões atuais como *.pre-jogos. Reverter: sudo tools/reverter-jogos.sh
set -eu
RAIZ=$(cd "$(dirname "$0")/.." && pwd)
for c in wm bar session-start; do
    A=/nigor/bin/nigor-$c
    [ -e "$A.pre-jogos" ] || cp -a "$A" "$A.pre-jogos"
done
for c in wm bar; do "$RAIZ/tools/instalar.sh" "$c"; done
install -m 755 "$RAIZ/bin/nigor-session-start" /nigor/bin/nigor-session-start
install -m 644 "$RAIZ/etc/nigor/picom.conf" /nigor/etc/nigor/picom.conf
echo "Instalado. O picom novo e o nigor-wm entram no próximo login."

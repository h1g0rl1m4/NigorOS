#!/bin/sh
# Ensaio do vidro no Xephyr :2 com picom (nunca na sessão viva).
# uso: tools/ensaio-vidro.sh SAIDA.png MATERIAL GRAPHICS [TEMA] [COMANDO_EXTRA]
#   GRAPHICS=nocomp corre sem compositor. FUNDO=ficheiro.ppm (por omissão: barras de teste).
#   ESPERA=segundos até à captura (2.5).
set -u
R=$(cd "$(dirname "$0")/.." && pwd); OUT=$1; MAT=$2; GFX=$3; TEMA=${4:-dark}; EXTRA=${5:-}
B=$R/build; D=:2
[ -x "$B/raiz" ] || cc -O2 -o "$B/raiz" "$R/tools/raiz.c" -lX11
FUNDO=${FUNDO:-$B/ensaio-fundo.ppm}
[ -f "$FUNDO" ] || ffmpeg -loglevel error -y -f lavfi -i testsrc2=s=1280x800 -frames:v 1 "$FUNDO"
CFG=$(mktemp -d); mkdir -p "$CFG/nigor"
printf '[appearance]\ntheme=%s\nfont_size=13\nmaterial=%s\ngraphics=%s\n[window_manager]\nwobbly=false\n[taskbar]\nauto_hide=false\nheight=44\n' \
    "$TEMA" "$MAT" "$GFX" > "$CFG/nigor/settings.conf"
Xephyr $D -screen 1280x800 -ac -nolisten tcp >/dev/null 2>&1 & XP=$!
sleep 1.2
export DISPLAY=$D XDG_CONFIG_HOME="$CFG" NIGOR_LOCAL="$R"; unset NIGOR_USER_CONF
"$B/raiz" "$FUNDO"
[ "$GFX" = nocomp ] || picom --config "$R/etc/nigor/picom.conf" --backend xrender >/dev/null 2>&1 &
sleep 0.6
"$B/nigor-wm" >/dev/null 2>&1 &
sleep 0.5
"$B/nigor-bar" >/dev/null 2>&1 &
xterm -geometry 60x12+40+40 -T Terminal -e sh -c 'echo "texto atrás do vidro"; sleep 60' &
sleep 1
[ -n "$EXTRA" ] && sh -c "$EXTRA" &
sleep "${ESPERA:-2.5}"
scrot -o "$OUT"
kill $XP 2>/dev/null; wait 2>/dev/null; rm -rf "$CFG"

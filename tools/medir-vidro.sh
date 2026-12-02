#!/bin/bash
# CPU (% de um núcleo) de Xephyr, picom e nigor-bar com o vidro, no Xephyr :2.
# A barra mostra segundos: um redesenho por segundo. MENU=1 mantém o menu aberto.
# uso: tools/medir-vidro.sh MATERIAL GRAPHICS [SEGUNDOS=20]
set -u
R=$(cd "$(dirname "$0")/.." && pwd); B=$R/build; MAT=$1; GFX=$2; SECS=${3:-20}; D=:2
[ -x "$B/raiz" ] || cc -O2 -o "$B/raiz" "$R/tools/raiz.c" -lX11
F=$B/ensaio-fundo-1080.ppm
[ -f "$F" ] || ffmpeg -loglevel error -y -f lavfi -i testsrc2=s=1920x1080 -frames:v 1 "$F"
CFG=$(mktemp -d); mkdir -p "$CFG/nigor"
printf '[appearance]\ntheme=dark\nfont_size=13\nmaterial=%s\ngraphics=%s\n[window_manager]\nwobbly=false\n[taskbar]\nauto_hide=false\nheight=44\nshow_seconds=true\n' "$MAT" "$GFX" > "$CFG/nigor/settings.conf"
Xephyr $D -screen 1920x1080 -ac -nolisten tcp >/dev/null 2>&1 & XP=$!
sleep 1.2
export DISPLAY=$D XDG_CONFIG_HOME="$CFG" NIGOR_LOCAL="$R"; unset NIGOR_USER_CONF
"$B/raiz" "$F"
picom --config "$R/etc/nigor/picom.conf" --backend xrender >/dev/null 2>&1 & PP=$!
sleep 0.6
"$B/nigor-wm" >/dev/null 2>&1 & WP=$!
sleep 0.4
"$B/nigor-bar" >/dev/null 2>&1 & BP=$!
[ "${MENU:-0}" = 1 ] && NIGOR_MENU_PROBE_MS=$(( (SECS + 5) * 1000 )) "$B/nigor-menu" --probe >/dev/null 2>&1 &
sleep 3
t() { awk '{print $14+$15}' /proc/$1/stat; }
a=$(t $XP); b=$(t $PP); c=$(t $BP)
sleep "$SECS"
HZ=$(getconf CLK_TCK)
printf '%s/%s menu=%s: Xephyr %.2f %%  picom %.2f %%  nigor-bar %.2f %%\n' "$MAT" "$GFX" "${MENU:-0}" \
  "$(echo "($(t $XP)-$a)*100/$HZ/$SECS" | bc -l)" "$(echo "($(t $PP)-$b)*100/$HZ/$SECS" | bc -l)" "$(echo "($(t $BP)-$c)*100/$HZ/$SECS" | bc -l)"
kill $BP $WP $PP $XP 2>/dev/null; wait 2>/dev/null; rm -rf "$CFG"

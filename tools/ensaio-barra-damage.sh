#!/bin/sh
# Regressão da barra que desaparecia (3/12): janelas por baixo das cápsulas desenham e são destruídas
# com DamageNotify em voo. Antes: BadDamage em XDamageSubtract e a barra saía. Xephyr :3, com picom.
# uso: tools/ensaio-barra-damage.sh   -> VIVA (passa) ou MORREU (falha)
R=$(cd "$(dirname "$0")/.." && pwd); B=$R/build
[ -x "$B/tormenta-damage" ] || cc -O2 -o "$B/tormenta-damage" "$R/tools/tormenta-damage.c" -lX11
CFG=$(mktemp -d); mkdir -p "$CFG/nigor"
printf '[appearance]\ntheme=dark\nmaterial=liquid\ngraphics=premium\n[taskbar]\nheight=56\nauto_hide=false\n' > "$CFG/nigor/settings.conf"
Xephyr :3 -screen 1280x800 -ac -nolisten tcp >/dev/null 2>&1 & XP=$!; sleep 1.2
export DISPLAY=:3 XDG_CONFIG_HOME=$CFG NIGOR_LOCAL=$R; unset NIGOR_USER_CONF
"$B/raiz" "$B/ensaio-fundo.ppm"
picom --config "$R/etc/nigor/picom.conf" --backend xrender >/dev/null 2>&1 & sleep 0.8
"$B/nigor-wm" >/dev/null 2>&1 & sleep 0.4
"$B/nigor-bar" >"$CFG/bar.log" 2>&1 & BP=$!; sleep 2
"$B/tormenta-damage" 60; sleep 1
if kill -0 $BP 2>/dev/null; then echo VIVA; r=0; else echo MORREU; tail -5 "$CFG/bar.log"; r=1; fi
kill $XP; wait 2>/dev/null; rm -rf "$CFG"; exit $r

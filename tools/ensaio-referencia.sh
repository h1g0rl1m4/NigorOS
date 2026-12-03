#!/bin/sh
# Ensaio visual contra as referências (docs/conceito-red-velvet): Xephyr 1920×1080 com o fundo da
# referência, as mesmas aplicações fixadas e abertas, e captura do ecrã real para comparar.
# uso: tools/ensaio-referencia.sh SAIDA.png FUNDO.ppm [ALTURA_BARRA] [COMANDO_EXTRA]
#   Variáveis: CONF (linhas extra para o settings.conf), ESPERA (segundos antes da captura).
set -u
R=$(cd "$(dirname "$0")/.." && pwd); B=$R/build; OUT=$1; FUNDO=$2; ALT=${3:-56}; EXTRA=${4:-}
CFG=$(mktemp -d); mkdir -p "$CFG/nigor"
printf '[appearance]\ntheme=dark\nfont_size=13\nmaterial=liquid\ngraphics=premium\n[taskbar]\nauto_hide=false\nheight=%s\nshow_cpu=false\nshow_ram=false\nshow_hostname=false\n%b\n' \
    "$ALT" "${CONF:-}" > "$CFG/nigor/settings.conf"
printf '%s\n' nigor-files.desktop chromium.desktop xterm.desktop l3afpad.desktop nigor-calculator.desktop \
    nigor-appcenter.desktop nigor-settings.desktop nigor-security-center.desktop nigor-trash.desktop > "$CFG/nigor/dock.list"
mkdir -p "$CFG/data/applications"; cp "$R/share/applications/nigor-trash.desktop" "$CFG/data/applications/"
for f in "$HOME"/.local/share/applications/*.desktop; do [ -e "$f" ] && ln -sf "$f" "$CFG/data/applications/"; done
Xephyr :5 -screen 1920x1080 -ac -nolisten tcp >/dev/null 2>&1 & XP=$!; sleep 1.2
ln -sf "$HOME/.local/share/recently-used.xbel" "$CFG/data/recently-used.xbel" 2>/dev/null
export DISPLAY=:5 XDG_CONFIG_HOME=$CFG XDG_DATA_HOME=$CFG/data NIGOR_LOCAL=$R; unset NIGOR_USER_CONF
"$B/raiz" "$FUNDO"
picom --config "$R/etc/nigor/picom.conf" --backend xrender >/dev/null 2>&1 & sleep 0.6
"$B/nigor-wm" >/dev/null 2>&1 & sleep 0.4
"$B/nigor-bar" >"$CFG/bar.log" 2>&1 &
sleep 0.8
if [ "${APPS:-1}" = 1 ]; then
    "$B/nigor-files" >/dev/null 2>&1 & sleep 0.6
    xterm -geometry 80x20+60+60 >/dev/null 2>&1 & sleep 0.4
    l3afpad >/dev/null 2>&1 & sleep 0.6
fi
[ -n "$EXTRA" ] && sh -c "$EXTRA" >"${OUT%.png}.log" 2>&1 &
sleep "${ESPERA:-3}"
scrot -o "$OUT"
kill $XP 2>/dev/null; wait 2>/dev/null; rm -rf "$CFG"

#!/bin/sh
# Ensaio num X aninhado (Xephyr :2), nunca na sessão viva.
# uso: tools/ensaio.sh ETIQUETA [BINDIR]
#   ETIQUETA  prefixo das capturas (ex.: antes, fase3)
#   BINDIR    onde estão os nigor-* a ensaiar (por omissão: build/)
# Gera capturas/ETIQUETA-{dark,light}-{sessao,definicoes,login}.png
set -u
RAIZ=$(cd "$(dirname "$0")/.." && pwd)
ETIQ=${1:?etiqueta}
BIN=${2:-$RAIZ/build}
OUT=$RAIZ/capturas
mkdir -p "$OUT"
D=:2

for TEMA in dark light; do
    CFG=$(mktemp -d)
    mkdir -p "$CFG/nigor"
    cat > "$CFG/nigor/settings.conf" <<EOF
[wallpaper]
path=$RAIZ/share/wallpapers/default.png
mode=scale
[appearance]
theme=$TEMA
font_size=14
[window_manager]
border_width=2
titlebar_height=24
wobbly=false
[taskbar]
auto_hide=false
height=44
EOF
    Xephyr $D -screen 1280x800 -ac -nolisten tcp >/dev/null 2>&1 &
    XPID=$!
    sleep 1.5
    (
        export DISPLAY=$D XDG_CONFIG_HOME="$CFG" NIGOR_LOCAL="$RAIZ"
        unset NIGOR_USER_CONF
        "$BIN/nigor-wm" >/dev/null 2>&1 &
        sleep 0.7
        "$BIN/nigor-desktop" >/dev/null 2>&1 &
        "$BIN/nigor-bar" >/dev/null 2>&1 &
        sleep 0.7
        xterm -geometry 70x16+60+60 -T "Terminal" -e sh -c 'echo NigorOS; sleep 60' &
        xterm -geometry 50x10+520+330 -T "Segunda janela" -e sh -c 'sleep 60' &
        sleep 2
        scrot -o "$OUT/$ETIQ-$TEMA-sessao.png"
        # Alt+Tab: o switcher desenha para um ficheiro, sem agarrar o teclado.
        if "$BIN/nigor-switcher" --dump "$OUT/$ETIQ-$TEMA-switcher.ppm" >/dev/null 2>&1; then
            ffmpeg -loglevel error -y -i "$OUT/$ETIQ-$TEMA-switcher.ppm" "$OUT/$ETIQ-$TEMA-switcher.png"
        fi
        rm -f "$OUT/$ETIQ-$TEMA-switcher.ppm"
        "$BIN/nigor-settings" >/dev/null 2>&1 &
        sleep 2
        scrot -o "$OUT/$ETIQ-$TEMA-definicoes.png"
        # Página "Janelas" (toggles e seletores), se o auxiliar de clique existir.
        if [ -x "$RAIZ/build/clique" ]; then
            eval "$(xwininfo -name 'Definições do NigorOS' 2>/dev/null | awk '/Absolute upper-left X/{print "WX="$4} /Absolute upper-left Y/{print "WY="$4}')"
            if [ -n "${WX:-}" ]; then
                "$RAIZ/build/clique" $((WX + 60)) $((WY + 160))
                sleep 1
                scrot -o "$OUT/$ETIQ-$TEMA-definicoes-janelas.png"
            fi
        fi
    )
    kill $XPID 2>/dev/null
    wait $XPID 2>/dev/null
    rm -rf "${CFG:?}"
done
ls -1 "$OUT" | grep "^$ETIQ-"

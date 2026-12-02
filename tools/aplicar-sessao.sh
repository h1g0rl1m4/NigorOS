#!/bin/sh
# Depois de instalar-recuperacao.sh, aplica à sessão aberta (SEM sudo):
#  1. corrige ~/.config/nigor/shortcuts.conf (cópia em .pre-recuperacao):
#     - Super+setas apontavam para «nigor-wm snap L» sem --msg (o snap não funcionava);
#     - as capturas apontavam para ~/.local/bin (versão de 18/11 que nunca foi instalada);
#     o ficheiro do sistema já tem os dois atalhos certos;
#  2. picom com glx (o Xorg deixa de estar a ~97 % de CPU);
#  3. reinicia a barra (com os mesmos argumentos) e a bandeja; recarrega os atalhos.
set -u
U=${XDG_CONFIG_HOME:-$HOME/.config}/nigor/shortcuts.conf
if [ -f "$U" ]; then
    [ -e "$U.pre-recuperacao" ] || cp -a "$U" "$U.pre-recuperacao"
    grep -v -e 'nigor-wm snap ' -e '/.local/bin/nigor-capture' "$U.pre-recuperacao" > "$U"
    echo "atalhos do utilizador corrigidos (cópia em $U.pre-recuperacao)"
fi
if ! pgrep -af 'picom .*--backend glx' >/dev/null; then
    pkill -x picom; sleep 0.6
    picom -b --config /nigor/etc/nigor/picom.conf --backend glx --vsync --no-fading-openclose 2>/dev/null ||
        picom -b --config /nigor/etc/nigor/picom.conf --backend xrender --vsync --no-fading-openclose
fi
args=$(pgrep -a -x nigor-bar | cut -d' ' -f3-)
pkill -x nigor-bar; pkill -x nigor-tray; sleep 0.6
setsid /nigor/bin/nigor-bar >/tmp/nigor-bar.log 2>&1 < /dev/null &
echo "$args" | while read -r a; do
    [ -n "$a" ] && setsid /nigor/bin/nigor-bar $a >/tmp/nigor-bar-2.log 2>&1 < /dev/null &
done
setsid /nigor/bin/nigor-tray >/tmp/nigor-tray.log 2>&1 < /dev/null &
pkill -HUP -x nigor-hotkeys
sleep 1
pgrep -a -x nigor-bar; pgrep -a -x nigor-tray
echo "sessão atualizada. O WM novo entra no próximo login."

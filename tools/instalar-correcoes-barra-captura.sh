#!/bin/sh
# Instala as correções de 3/12: barra que caía (BadDamage no vidro dinâmico partilhado), o fluxo das
# capturas (área de transferência image/png, notificação com miniatura, clicar abre a imagem) e as
# interfaces aproximadas das referências Red Velvet (Dock, menu, Definições, Ficheiros, centro de
# controlo, bloqueio). O settings.conf do sistema e o atalho da Lixeira ficam com cópia .anterior.
# Cada binário anterior fica em /nigor/bin/nigor-X.anterior. Depois reinicia, na sessão gráfica do
# utilizador, a barra e o servidor de notificações (os outros componentes abrem já a versão nova).
# uso: sudo tools/instalar-correcoes-barra-captura.sh
set -eu
R=$(cd "$(dirname "$0")/.." && pwd)
for c in bar notify capture menu settings files lock appcenter power security network toast tray mixer; do
    "$R/tools/instalar.sh" "$c"
done
for par in "etc/nigor/settings.conf:/nigor/etc/nigor/settings.conf" \
           "share/applications/nigor-trash.desktop:/usr/local/share/applications/nigor-trash.desktop"; do
    origem=$R/${par%%:*}; alvo=${par#*:}
    cmp -s "$origem" "$alvo" 2>/dev/null || install -D -m 644 -b -S .anterior "$origem" "$alvo"
done
U=${SUDO_USER:-}
[ -n "$U" ] || exit 0
UID_N=$(id -u "$U"); RUN=/run/user/$UID_N
as_user() { sudo -u "$U" env DISPLAY=:0 XAUTHORITY="/home/$U/.Xauthority" XDG_RUNTIME_DIR="$RUN" \
    DBUS_SESSION_BUS_ADDRESS="unix:path=$RUN/bus" HOME="/home/$U" "$@"; }
pkill -u "$U" -x nigor-bar || true
pkill -u "$U" -f nigor-bar-corrigida || true
pkill -u "$U" -x nigor-notify || true
sleep 0.5
as_user setsid -f sh -c 'exec /nigor/bin/nigor-notify >>/tmp/nigor-notify.log 2>&1'
as_user setsid -f sh -c 'exec /nigor/bin/nigor-bar >>/tmp/nigor-bar.log 2>&1'
sleep 1
pgrep -u "$U" -x nigor-bar >/dev/null && echo "barra: a correr" || echo "barra: NÃO arrancou (ver /tmp/nigor-bar.log)"
pgrep -u "$U" -x nigor-notify >/dev/null && echo "notificações: a correr" || echo "notificações: NÃO arrancou"

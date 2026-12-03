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
# Terminar as instâncias antigas e esperar que saiam de facto: enquanto existem, guardam a seleção X
# da barra e o nome no D-Bus, e as novas saem logo por já haver outra a correr.
# Pela linha de comando exata: uma barra que se reiniciou com versões antigas chama-se «exe».
ALVOS='^(/nigor/bin/nigor-bar|/home/[^/]+/\.cache/nigor/nigor-bar-corrigida|/nigor/bin/nigor-notify)$'
pkill -u "$U" -f "$ALVOS" || true
i=0
while pgrep -u "$U" -f "$ALVOS" >/dev/null && [ $i -lt 25 ]; do sleep 0.2; i=$((i + 1)); done
# Arranque pelo gestor de serviços do utilizador (o arranque por «sudo -u … setsid» morria sem rasto
# a seguir ao sudo); se não houver, fica o método antigo.
arrancar() {
    systemd-run --user --machine="$U@.host" --collect --quiet --unit="$1-$(date +%s)" \
        --setenv=DISPLAY=:0 --setenv=XAUTHORITY="/home/$U/.Xauthority" --setenv=XDG_RUNTIME_DIR="$RUN" \
        --setenv=DBUS_SESSION_BUS_ADDRESS="unix:path=$RUN/bus" --setenv=HOME="/home/$U" \
        --setenv=XDG_CONFIG_HOME="/home/$U/.config" "/nigor/bin/$1" 2>/dev/null ||
        as_user setsid -f sh -c "exec /nigor/bin/$1 </dev/null >>/tmp/$1.log 2>&1"
}
arrancar nigor-notify
arrancar nigor-bar
sleep 3
pgrep -u "$U" -f '^/nigor/bin/nigor-bar$' >/dev/null && echo "barra: a correr" || echo "barra: NÃO arrancou (ver /tmp/nigor-bar.log)"
pgrep -u "$U" -f '^/nigor/bin/nigor-notify$' >/dev/null && echo "notificações: a correr" || echo "notificações: NÃO arrancou"

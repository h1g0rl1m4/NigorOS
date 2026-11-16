#!/bin/sh
# Fase Nigor da segurança: notificações nativas, integração CyberSafe (barra, painel,
# Centro), menu/Definições com CyberSafe opcional, firewall consentida e arranque do
# servidor de notificações na sessão. Corre com sudo, depois de `make OUT=build check`.
#   sudo tools/instalar-fase-seguranca.sh
# Cópias: /nigor/bin/<nome>.pre-seguranca (só na primeira vez).
# Reverter: sudo tools/reverter-fase-seguranca.sh
# NÃO liga a firewall, NÃO ativa o cybersafe-linux.service, NÃO mexe no pacote CyberSafe.
set -eu
RAIZ=$(cd "$(dirname "$0")/.." && pwd)
guardar() { [ ! -e "$1" ] || [ -e "$1.pre-seguranca" ] || cp -a "$1" "$1.pre-seguranca"; }
for c in bar security security-center menu settings notify; do
    guardar "/nigor/bin/nigor-$c"
    "$RAIZ/tools/instalar.sh" "$c"
done
for s in nigor-session-start nigor-firewall; do
    guardar "/nigor/bin/$s"
    install -m 755 "$RAIZ/bin/$s" "/nigor/bin/$s"
done
chown root:root /nigor/bin/nigor-session-start /nigor/bin/nigor-firewall
# Notificações já nesta sessão (a partir do próximo login é a sessão que o arranca).
echo "instalado. Para ter notificações já, sem sair da sessão: /nigor/bin/nigor-notify &"

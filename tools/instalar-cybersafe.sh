#!/bin/sh
# Integração CyberSafe 0.2.4-2 no NigorOS: barra (estado), painel, Centro de
# Segurança, menu e Definições. Corre com sudo, depois de `make OUT=build check`.
#   sudo tools/instalar-cybersafe.sh
# Guarda os binários atuais como /nigor/bin/nigor-X.pre-cybersafe (só na primeira vez).
# Reverter: sudo tools/reverter-cybersafe.sh
# Não toca no pacote CyberSafe, no serviço cybersafe-linux nem em configurações.
set -eu
RAIZ=$(cd "$(dirname "$0")/.." && pwd)
for c in bar security settings menu; do
    A=/nigor/bin/nigor-$c
    [ ! -e "$A" ] || [ -e "$A.pre-cybersafe" ] || cp -a "$A" "$A.pre-cybersafe"
done
for c in bar security security-center settings menu; do
    "$RAIZ/tools/instalar.sh" "$c"
done
# Adaptador oficial do CyberSafe, para /nigor poder recompilar a barra e o painel.
mkdir -p /nigor/third_party
cp -a "$RAIZ/third_party/cybersafe" /nigor/third_party/
chown -R root:root /nigor/third_party
# Ícone e nome da janela do Centro de Segurança na barra (StartupWMClass).
install -D -m 644 "$RAIZ/share/applications/nigor-security-center.desktop" \
    /usr/local/share/applications/nigor-security-center.desktop
echo "CyberSafe integrado. Entra em uso no próximo login (ou: pkill -x nigor-bar; a sessão relança-a)."

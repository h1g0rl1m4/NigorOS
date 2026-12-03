#!/bin/sh
# Instala em /nigor um componente já aprovado do redesign. Corre com sudo.
# uso: sudo tools/instalar.sh COMPONENTE   (bar, wm, settings, switcher, desktop, login, network, security, security-center, menu, toast, ...)
# Cópias: /nigor/bin/nigor-X.anterior (a versão que estava antes DESTA instalação) e
# /nigor/bin/nigor-X.pre-redesign (a original, de antes de todo o redesenho; só na 1.ª vez).
# Voltar à versão anterior:  sudo cp -a /nigor/bin/nigor-X.anterior /nigor/bin/nigor-X
# Voltar à original:         sudo cp -a /nigor/bin/nigor-X.pre-redesign /nigor/bin/nigor-X
# O binário novo só entra em uso no próximo login; nada é reiniciado aqui.
set -eu
RAIZ=$(cd "$(dirname "$0")/.." && pwd)
C=${1:?componente}
case "$C" in
    bar) FONTE=src/bar ;;
    wm|settings|switcher|desktop|login|network|security|toast|wobbly|tray|display|menu|osd|notify|lock|clip|teclado|widgets|power|files|appcenter|mixer|capture) FONTE=src/$C ;;
    index-watch) FONTE=src/index ;;
    security-center) FONTE=src/security ;;
    *) echo "componente desconhecido: $C" >&2; exit 2 ;;
esac
NOVO=$RAIZ/build/nigor-$C
ALVO=/nigor/bin/nigor-$C
[ -x "$NOVO" ] || { echo "falta $NOVO (corre: make OUT=build)" >&2; exit 1; }
# Um componente novo não tem versão anterior a guardar.
[ -e "$ALVO.pre-redesign" ] || [ ! -e "$ALVO" ] || cp -a "$ALVO" "$ALVO.pre-redesign"
# A anterior só muda quando o binário muda de facto (reinstalar o mesmo não a apaga).
[ ! -e "$ALVO" ] || cmp -s "$NOVO" "$ALVO" || cp -a "$ALVO" "$ALVO.anterior"
install -m 755 "$NOVO" "$ALVO"
# Fontes do componente e o desenho partilhado, para /nigor poder recompilar.
mkdir -p "/nigor/$FONTE"
cp -a "$RAIZ/$FONTE/." "/nigor/$FONTE/"
cp -a "$RAIZ/src/ui/." /nigor/src/ui/
install -m 644 "$RAIZ/Makefile" /nigor/Makefile
install -m 644 "$RAIZ/REDESIGN.md" /nigor/REDESIGN.md
chown -R root:root "/nigor/$FONTE" /nigor/src/ui /nigor/Makefile /nigor/REDESIGN.md "$ALVO"
cmp "$NOVO" "$ALVO" && echo "instalado: $ALVO (anterior em $ALVO.anterior)"
